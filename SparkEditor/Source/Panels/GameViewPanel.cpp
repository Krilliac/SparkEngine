/**
 * @file GameViewPanel.cpp
 * @brief Game viewport panel with full FPS HUD — shows player camera perspective
 * @author Spark Engine Team
 * @date 2025
 */

#include "GameViewPanel.h"
#include "DevicePreview.h"
#include "../Core/EditorIcons.h"
#include "../Core/EditorFonts.h"
#include "../Core/ProjectManager.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "Utils/LogMacros.h"
#include "Engine/ECS/Components.h"
#include <imgui.h>
#include <iostream>
#include <cmath>
#include <cstdio>
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{
    namespace
    {
        /**
         * @brief Fixed colours of the simulated scene backdrop and FPS HUD drawn inside the Game View.
         *
         * These stand in for a game's own art, which does not follow the editor theme: the HUD must
         * read the same over a Dark, Light or high-contrast editor. They are therefore one named
         * table (Ember Signal spec section 4.2 step 3) rather than theme roles. Faded entries hold
         * their full-strength alpha and are scaled at the draw site with FadeHud().
         */
        struct GameHudColors
        {
            // Scene backdrop shown when no camera image is available.
            ImU32 letterbox;
            ImU32 backdrop;
            ImU32 skyZenith;
            ImU32 skyHorizon;
            ImU32 ground;
            ImU32 groundGrid;
            ImU32 structure;
            ImU32 previewLabel;
            ImU32 previewHint;
            ImU32 releaseHint;

            // Shared HUD panels.
            ImU32 panelBg;
            ImU32 panelBgSoft;
            ImU32 panelBorder;
            ImU32 shadow;
            ImU32 textBright;
            ImU32 good;
            ImU32 warn;
            ImU32 bad;
            ImU32 accent;

            // Crosshair and hit marker.
            ImU32 crosshair;
            ImU32 hitMarker;

            // Health, armor and stamina.
            ImU32 armorBorder;
            ImU32 armorFill;
            ImU32 armorText;
            ImU32 healthBorder;
            ImU32 healthHighlight;
            ImU32 staminaTrack;
            ImU32 staminaFill;

            // Ammo and weapon.
            ImU32 ammoIcon;
            ImU32 ammoSeparator;
            ImU32 ammoMax;
            ImU32 ammoReserve;
            ImU32 reloadTrack;
            ImU32 fireMode;
            ImU32 weaponText;
            ImU32 weaponSlotIdle;

            // Minimap.
            ImU32 mapBg;
            ImU32 mapRim;
            ImU32 mapRing;
            ImU32 mapGrid;
            ImU32 mapNorth;
            ImU32 mapSouth;
            ImU32 mapPlayerOutline;
            ImU32 mapObjective;
            ImU32 mapBearing;

            // Kill feed, objective, scoreboard, vignette and prompts.
            ImU32 feedBg;
            ImU32 feedText;
            ImU32 objectiveFill;
            ImU32 scoreboardBg;
            ImU32 scoreboardHeader;
            ImU32 scoreboardLocalRow;
            ImU32 scoreboardLocalText;
            ImU32 scoreboardText;
            ImU32 vignette;
            ImU32 promptBorder;
            ImU32 statsText;
        };

        constexpr GameHudColors GameHudPreviewPalette{
            .letterbox = IM_COL32(0, 0, 0, 255),
            .backdrop = IM_COL32(20, 22, 28, 255),
            .skyZenith = IM_COL32(16, 26, 48, 255),
            .skyHorizon = IM_COL32(48, 74, 110, 255),
            .ground = IM_COL32(32, 38, 28, 255),
            .groundGrid = IM_COL32(45, 52, 38, 180),
            .structure = IM_COL32(40, 45, 50, 150),
            .previewLabel = IM_COL32(80, 100, 120, 140),
            .previewHint = IM_COL32(80, 100, 120, 80),
            .releaseHint = IM_COL32(170, 190, 210, 170),
            .panelBg = IM_COL32(0, 0, 0, 160),
            .panelBgSoft = IM_COL32(0, 0, 0, 100),
            .panelBorder = IM_COL32(60, 70, 80, 150),
            .shadow = IM_COL32(0, 0, 0, 80),
            .textBright = IM_COL32(255, 255, 255, 240),
            .good = IM_COL32(76, 175, 80, 230),
            .warn = IM_COL32(245, 166, 35, 230),
            .bad = IM_COL32(229, 57, 53, 230),
            .accent = IM_COL32(45, 140, 240, 220),
            .crosshair = IM_COL32(255, 255, 255, 200),
            .hitMarker = IM_COL32(255, 255, 255, 255),
            .armorBorder = IM_COL32(60, 70, 90, 200),
            .armorFill = IM_COL32(45, 140, 240, 220),
            .armorText = IM_COL32(100, 170, 255, 240),
            .healthBorder = IM_COL32(60, 70, 60, 200),
            .healthHighlight = IM_COL32(255, 255, 255, 30),
            .staminaTrack = IM_COL32(0, 0, 0, 100),
            .staminaFill = IM_COL32(255, 200, 50, 180),
            .ammoIcon = IM_COL32(200, 200, 200, 200),
            .ammoSeparator = IM_COL32(120, 120, 120, 200),
            .ammoMax = IM_COL32(180, 180, 180, 200),
            .ammoReserve = IM_COL32(140, 140, 140, 180),
            .reloadTrack = IM_COL32(0, 0, 0, 150),
            .fireMode = IM_COL32(100, 100, 100, 150),
            .weaponText = IM_COL32(180, 190, 200, 200),
            .weaponSlotIdle = IM_COL32(80, 80, 80, 150),
            .mapBg = IM_COL32(15, 20, 25, 200),
            .mapRim = IM_COL32(60, 70, 80, 220),
            .mapRing = IM_COL32(40, 50, 60, 100),
            .mapGrid = IM_COL32(40, 50, 60, 80),
            .mapNorth = IM_COL32(200, 200, 200, 150),
            .mapSouth = IM_COL32(150, 150, 150, 100),
            .mapPlayerOutline = IM_COL32(100, 180, 255, 255),
            .mapObjective = IM_COL32(245, 200, 35, 200),
            .mapBearing = IM_COL32(180, 190, 200, 180),
            .feedBg = IM_COL32(0, 0, 0, 140),
            .feedText = IM_COL32(220, 220, 220, 220),
            .objectiveFill = IM_COL32(45, 140, 240, 160),
            .scoreboardBg = IM_COL32(10, 12, 18, 230),
            .scoreboardHeader = IM_COL32(150, 160, 170, 200),
            .scoreboardLocalRow = IM_COL32(45, 140, 240, 40),
            .scoreboardLocalText = IM_COL32(45, 180, 240, 255),
            .scoreboardText = IM_COL32(200, 210, 220, 220),
            .vignette = IM_COL32(229, 57, 53, 80),
            .promptBorder = IM_COL32(200, 200, 200, 100),
            .statsText = IM_COL32(200, 220, 200, 220),
        };

        /// @brief Scale a palette colour's alpha by @p fade (clamped to [0, 1]); used for fading HUD elements.
        ImU32 FadeHud(ImU32 color, float fade)
        {
            const float clamped = fade < 0.0f ? 0.0f : (fade > 1.0f ? 1.0f : fade);
            const auto alpha = static_cast<ImU32>(static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFFu) * clamped);
            return (color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
        }

        /// @brief Replace a palette colour's alpha; used where the original art sets an exact opacity.
        ImU32 WithHudAlpha(ImU32 color, ImU32 alpha)
        {
            return (color & ~IM_COL32_A_MASK) | ((alpha & 0xFFu) << IM_COL32_A_SHIFT);
        }
    } // namespace

    // Helper: clamp
    static float Clamp01(float v)
    {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }

    GameViewPanel::GameViewPanel() : EditorPanel("Game View", "game_view_panel") {}

    void GameViewPanel::ResetFPSHUDPreviewState()
    {
        m_showHUD = false;
        m_showCrosshair = true;
        m_showStats = false;
        m_showMinimap = true;
        m_showKillFeed = true;
        m_showDamageIndicators = true;
        m_showScoreboard = false;

        m_health = 85.0f;
        m_armor = 60.0f;
        m_stamina = 100.0f;
        m_ammo = 24;
        m_reserveAmmo = 90;
        m_currentWeaponSlot = 2;
        m_currentWeaponName = "Assault Rifle";
        m_isReloading = false;
        m_reloadProgress = 0.0f;

        m_killFeed.clear();
        m_killFeedSpawnTimer = 0.0f;
        m_damageIndicators.clear();
        m_damageSpawnTimer = 0.0f;
        m_hitMarkerTimer = 0.0f;
        m_hitMarkerHeadshot = false;
        m_vignetteIntensity = 0.0f;
        m_vignettePulse = 0.0f;
        m_weaponSwitchTimer = 0.0f;
        m_weaponSwitchName.clear();
        m_weaponSwitchSlot = 0;
        m_objectiveProgress = 0.65f;
        m_objectiveText = "Capture Point A";
        m_showInteraction = false;
        m_interactionPulse = 0.0f;
        m_playerAngle = 0.0f;
        m_totalTime = 0.0f;
        m_isCursorCaptured = false;
        m_cameraYaw = 0.0f;
        m_cameraPitch = 0.0f;
        m_cameraPosX = 128.5f;
        m_cameraPosY = 1.0f;
        m_cameraPosZ = 64.2f;
    }

    void GameViewPanel::SetFPSHUDPreviewEnabled(bool enabled)
    {
        // This is called for a project identity transition, including FPS to
        // FPS. Never carry simulated combat/camera state into another project.
        ResetFPSHUDPreviewState();
        m_fpsHUDPreviewAvailable = enabled;
        m_showHUD = enabled;
    }

    bool GameViewPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Game View panel with FPS HUD");

        // Pre-populate scoreboard for preview
        m_scoreboardEntries = {{"Player1", 15, 8, 2200, 32, true},      {"FragMaster", 18, 5, 2650, 45, false},
                               {"SniperElite", 12, 9, 1800, 28, false}, {"RocketJock", 10, 12, 1500, 55, false},
                               {"NovaCombat", 8, 7, 1200, 40, false},   {"GhostRecon", 14, 6, 2100, 38, false}};

        return true;
    }

    void GameViewPanel::Update(float deltaTime)
    {
        m_lastDeltaTime = deltaTime;

        // The HUD below is a play-mode simulation, not an editor preview clock.
        // Keep the stopped and paused Game View stable so Stop restores a
        // deterministic frame instead of continuing combat/objective activity.
        if (!m_isPlaying || !m_fpsHUDPreviewAvailable)
        {
            return;
        }

        m_totalTime += deltaTime;

        // Simulate health regeneration (slow)
        if (m_health < m_maxHealth && m_health > 30.0f)
        {
            m_health = std::min(m_maxHealth, m_health + 1.0f * deltaTime);
        }

        // Simulate stamina recovery
        m_stamina = std::min(100.0f, m_stamina + 5.0f * deltaTime);

        // Simulate ammo usage periodically
        if (m_ammo > 0 && fmod(m_totalTime, 4.0f) < deltaTime)
        {
            m_ammo = std::max(0, m_ammo - 1);
        }
        // Auto reload when empty
        if (m_ammo <= 0 && !m_isReloading)
        {
            m_isReloading = true;
            m_reloadProgress = 0.0f;
        }
        if (m_isReloading)
        {
            m_reloadProgress += deltaTime / 2.0f; // 2 sec reload
            if (m_reloadProgress >= 1.0f)
            {
                m_isReloading = false;
                m_reloadProgress = 0.0f;
                m_ammo = m_maxAmmo;
            }
        }

        // Spawn kill feed entries periodically
        m_killFeedSpawnTimer += deltaTime;
        if (m_killFeedSpawnTimer > 6.0f)
        {
            m_killFeedSpawnTimer = 0.0f;
            static const char* names[] = {"Player1",    "FragMaster", "SniperElite",
                                          "RocketJock", "NovaCombat", "GhostRecon"};
            static const char* weapons[] = {"Rifle", "Shotgun", "Sniper", "Rocket", "Pistol"};
            int ki = ((int)(m_totalTime * 3.7f)) % 6;
            int vi = ((int)(m_totalTime * 2.3f) + 1) % 6;
            int wi = ((int)(m_totalTime * 1.1f)) % 5;
            if (ki != vi)
            {
                SimKillFeedEntry entry;
                entry.killer = names[ki];
                entry.victim = names[vi];
                entry.weapon = weapons[wi];
                entry.headshot = (wi == 2); // Sniper = headshot
                entry.timer = 5.0f;
                m_killFeed.push_front(entry);
                while (m_killFeed.size() > 5)
                {
                    m_killFeed.pop_back();
                }
            }
        }

        // Update kill feed timers
        auto it = m_killFeed.begin();
        while (it != m_killFeed.end())
        {
            it->timer -= deltaTime;
            if (it->timer <= 0.0f)
            {
                it = m_killFeed.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // Spawn damage indicators periodically
        m_damageSpawnTimer += deltaTime;
        if (m_damageSpawnTimer > 8.0f)
        {
            m_damageSpawnTimer = 0.0f;
            SimDamageIndicator dmg;
            dmg.angle = fmod(m_totalTime * 1.7f, 6.2832f);
            dmg.intensity = 0.6f + 0.4f * sinf(m_totalTime);
            dmg.timer = 1.5f;
            dmg.maxTime = 1.5f;
            m_damageIndicators.push_back(dmg);
            m_health = std::max(15.0f, m_health - 15.0f);

            // Hit marker
            m_hitMarkerTimer = 0.3f;
            m_hitMarkerHeadshot = false;
        }

        // Update damage indicators
        auto dit = m_damageIndicators.begin();
        while (dit != m_damageIndicators.end())
        {
            dit->timer -= deltaTime;
            if (dit->timer <= 0.0f)
            {
                dit = m_damageIndicators.erase(dit);
            }
            else
            {
                ++dit;
            }
        }

        // Update hit marker
        if (m_hitMarkerTimer > 0.0f)
        {
            m_hitMarkerTimer -= deltaTime;
        }

        // Low health vignette
        float healthPct = m_health / m_maxHealth;
        if (healthPct < 0.3f)
        {
            m_vignetteIntensity = 1.0f - (healthPct / 0.3f);
            m_vignettePulse += deltaTime * 3.0f;
        }
        else
        {
            m_vignetteIntensity = 0.0f;
            m_vignettePulse = 0.0f;
        }

        // Weapon switch timer
        if (m_weaponSwitchTimer > 0.0f)
        {
            m_weaponSwitchTimer -= deltaTime;
        }

        // Simulate player rotation for minimap
        m_playerAngle += deltaTime * 0.3f;

        // Objective progress simulation
        m_objectiveProgress = 0.5f + 0.3f * sinf(m_totalTime * 0.2f);

        // Interaction prompt pulse
        m_interactionPulse += deltaTime * 2.0f;
    }

    void GameViewPanel::Render()
    {
        if (!IsVisible())
        {
            return;
        }

        if (BeginPanel())
        {
            RenderToolbar();
            CaptureMessage();
            if (!m_sequenceExport && !m_previewPose)
            {
                HandleInput(m_lastDeltaTime);
            }
            RenderGameContent();
        }
        else
        {
            StopCapture();
            // Panel is collapsed — release cursor if captured
            if (m_isCursorCaptured)
            {
                m_isCursorCaptured = false;
            }
        }
        EndPanel();
    }

    void GameViewPanel::Shutdown()
    {
        StopCapture();
        m_recorder.Wait();
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down Game View panel");
#ifdef _WIN32
        m_dsv.Reset();
        m_depthTexture.Reset();
        m_srv.Reset();
        m_rtv.Reset();
        m_renderTarget.Reset();
        m_context.Reset();
        m_device.Reset();
#endif
    }

#ifdef _WIN32
    void GameViewPanel::SetDevice(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        m_device = device;
        m_context = context;
        CreateRenderTexture(640, 360);
    }

    void GameViewPanel::CreateRenderTexture(int width, int height)
    {
        if (!m_device || width <= 0 || height <= 0 ||
            (width == m_renderTextureWidth && height == m_renderTextureHeight && m_srv && m_rtv && m_dsv))
            return;

        const auto releaseTargets = [this]()
        {
            m_dsv.Reset();
            m_depthTexture.Reset();
            m_srv.Reset();
            m_rtv.Reset();
            m_renderTarget.Reset();
            m_renderTextureWidth = 0;
            m_renderTextureHeight = 0;
        };

        releaseTargets();

        D3D11_TEXTURE2D_DESC colorDesc{};
        colorDesc.Width = static_cast<UINT>(width);
        colorDesc.Height = static_cast<UINT>(height);
        colorDesc.MipLevels = 1;
        colorDesc.ArraySize = 1;
        colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        colorDesc.SampleDesc.Count = 1;
        colorDesc.Usage = D3D11_USAGE_DEFAULT;
        colorDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(m_device->CreateTexture2D(&colorDesc, nullptr, &m_renderTarget)) ||
            FAILED(m_device->CreateRenderTargetView(m_renderTarget.Get(), nullptr, &m_rtv)) ||
            FAILED(m_device->CreateShaderResourceView(m_renderTarget.Get(), nullptr, &m_srv)))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "GameViewPanel: failed to create color render target");
            releaseTargets();
            return;
        }

        D3D11_TEXTURE2D_DESC depthDesc{};
        depthDesc.Width = static_cast<UINT>(width);
        depthDesc.Height = static_cast<UINT>(height);
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = 1;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = 1;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(m_device->CreateTexture2D(&depthDesc, nullptr, &m_depthTexture)) ||
            FAILED(m_device->CreateDepthStencilView(m_depthTexture.Get(), nullptr, &m_dsv)))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "GameViewPanel: failed to create depth target");
            releaseTargets();
            return;
        }

        m_renderTextureWidth = width;
        m_renderTextureHeight = height;
    }

    bool GameViewPanel::RenderWorldToTexture(int width, int height)
    {
        CreateRenderTexture(width, height);
        if (!m_context || !m_graphics || !m_world || !m_rtv || !m_dsv)
            return false;

        auto cameras = m_world->GetRegistry().view<::Transform, ::Camera>();
        EntityID cameraEntity = entt::null;
        for (EntityID entity : cameras)
        {
            if (cameraEntity == entt::null)
                cameraEntity = entity;
            if (cameras.get<::Camera>(entity).isMainCamera)
            {
                cameraEntity = entity;
                break;
            }
        }
        if (cameraEntity == entt::null)
            return false;

        const auto& camera = cameras.get<::Camera>(cameraEntity);
        using namespace DirectX;
        // Pose comes from this panel's fly camera (seeded from the scene camera in
        // SetWorld); lens settings come from the scene camera component with safe bounds.
        auto pose = m_previewPose;
        if (m_sequenceExport)
            pose = m_sequenceExport->Sample(static_cast<float>(m_frame) / static_cast<float>(m_output.fps));
        const auto shot = pose.value_or(
            CinematicCameraPose{m_cameraPosX, m_cameraPosY, m_cameraPosZ, m_cameraYaw, m_cameraPitch, camera.fov});
        const XMMATRIX rotation = XMMatrixRotationRollPitchYaw(shot.pitch, shot.yaw, 0.0f);
        const XMFLOAT3 eyePosition{shot.x, shot.y, shot.z};
        const XMVECTOR eye = XMLoadFloat3(&eyePosition);
        const XMVECTOR forward = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), rotation);
        const XMVECTOR up = XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), rotation);
        const XMMATRIX view = XMMatrixLookAtLH(eye, XMVectorAdd(eye, forward), up);
        const float aspect = static_cast<float>(std::max(1, width)) / static_cast<float>(std::max(1, height));
        const float safeFov = std::clamp(std::isfinite(shot.fov) ? shot.fov : 60.0f, 10.0f, 160.0f);
        const float safeNear = std::max(0.01f, std::isfinite(camera.nearPlane) ? camera.nearPlane : 0.1f);
        const float safeFar = std::max(safeNear + 1.0f, std::isfinite(camera.farPlane) ? camera.farPlane : 1000.0f);
        const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(safeFov), aspect, safeNear, safeFar);

        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> previousRTV;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> previousDSV;
        m_context->OMGetRenderTargets(1, previousRTV.GetAddressOf(), previousDSV.GetAddressOf());
        UINT previousViewportCount = 1;
        D3D11_VIEWPORT previousViewport{};
        m_context->RSGetViewports(&previousViewportCount, previousViewportCount ? &previousViewport : nullptr);
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> previousRS;
        m_context->RSGetState(previousRS.GetAddressOf());
        Microsoft::WRL::ComPtr<ID3D11BlendState> previousBlend;
        FLOAT previousBlendFactor[4] = {};
        UINT previousSampleMask = 0xffffffffu;
        m_context->OMGetBlendState(previousBlend.GetAddressOf(), previousBlendFactor, &previousSampleMask);
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> previousDSS;
        UINT previousStencilRef = 0;
        m_context->OMGetDepthStencilState(previousDSS.GetAddressOf(), &previousStencilRef);

        ID3D11RenderTargetView* target = m_rtv.Get();
        m_context->OMSetRenderTargets(1, &target, m_dsv.Get());
        const bool isLight = Spark::Ui::ActiveTokens().appearance == Spark::Ui::Appearance::Light;
        const float clear[4] = {isLight ? 0.22f : 0.075f, isLight ? 0.29f : 0.095f, isLight ? 0.40f : 0.14f, 1.0f};
        m_context->ClearRenderTargetView(m_rtv.Get(), clear);
        m_context->ClearDepthStencilView(m_dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        D3D11_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(width);
        viewport.Height = static_cast<float>(height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &viewport);
        const std::string projectRoot = ProjectManager::GetActiveProjectPath();
        Spark::RenderWorldBasic(*m_world, *m_graphics, m_meshCache, view, proj, projectRoot);

        m_context->RSSetState(previousRS.Get());
        m_context->OMSetBlendState(previousBlend.Get(), previousBlendFactor, previousSampleMask);
        m_context->OMSetDepthStencilState(previousDSS.Get(), previousStencilRef);
        m_context->OMSetRenderTargets(1, previousRTV.GetAddressOf(), previousDSV.Get());
        if (previousViewportCount)
            m_context->RSSetViewports(1, &previousViewport);
        return true;
    }
#endif

    bool GameViewPanel::HandleEvent(const std::string& eventType, void* eventData)
    {
        return false;
    }

    void GameViewPanel::SetWorld(World* world)
    {
        StopCapture();
        m_previewPose.reset();
        m_world = world;
        SyncFromSceneCamera();
    }

    void GameViewPanel::SyncFromSceneCamera()
    {
        if (!m_world)
        {
            return;
        }
        auto cameras = m_world->GetRegistry().view<::Transform, ::Camera>();
        for (EntityID entity : cameras)
        {
            const auto& camera = cameras.get<::Camera>(entity);
            if (!camera.isMainCamera && cameras.size_hint() > 1)
            {
                continue;
            }
            const auto& transform = cameras.get<::Transform>(entity);
            m_cameraPosX = transform.position.x;
            m_cameraPosY = transform.position.y;
            m_cameraPosZ = transform.position.z;
            m_cameraPitch = DirectX::XMConvertToRadians(transform.rotation.x);
            m_cameraYaw = DirectX::XMConvertToRadians(transform.rotation.y);
            break;
        }
    }

    void GameViewPanel::RenderToolbar()
    {
        if (!Spark::Ui::BeginPanelToolbar("##GameViewToolbar"))
        {
            return;
        }

        ImGui::SetNextItemWidth(Spark::Ui::Em(11.f));
        if (ImGui::BeginCombo("##Resolution", kDevicePreviews[m_resolution].name))
        {
            for (int i = 0; i < IM_ARRAYSIZE(kDevicePreviews); ++i)
            {
                const auto& profile = kDevicePreviews[i];
                if (ImGui::Selectable(profile.name, i == m_resolution))
                {
                    m_resolution = i;
                }
                if (ImGui::IsItemHovered() && i)
                {
                    ImGui::SetTooltip("%d x %d, scaled to fit the panel", profile.width, profile.height);
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Preview framing only. Device performance is not simulated.");
        }
        CaptureControls();
        ImGui::SameLine();
        if (!m_resolution)
        {
            ImGui::Checkbox("Lock AR", &m_lockAspectRatio);
        }
        else
        {
            ImGui::Checkbox("Safe area", &m_safeFrame);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Approximate margin for controls, display cutouts and system bars.");
            }
        }

        if (m_fpsHUDPreviewAvailable)
        {
            Spark::Ui::ToolbarSeparator();

            bool showHUD = m_showHUD;
            if (ImGui::Checkbox(ICON_FA_CROSSHAIRS " FPS HUD", &showHUD))
            {
                SetFPSHUDPreviewVisible(showHUD);
            }
            ImGui::SameLine();
            ImGui::Checkbox(ICON_FA_MAP " Map", &m_showMinimap);
            ImGui::SameLine();
            ImGui::Checkbox(ICON_FA_CHART_BAR " Stats", &m_showStats);
            ImGui::SameLine();
            ImGui::Checkbox(ICON_FA_SHIELD " Score", &m_showScoreboard);

            Spark::Ui::ToolbarSeparator();

            // Simulate actions
            if (Spark::Ui::IconButton("SimDamage", ICON_FA_BOLT, "Simulate taking damage"))
            {
                m_health = std::max(5.0f, m_health - 25.0f);
                SimDamageIndicator dmg;
                dmg.angle = fmod(m_totalTime * 2.1f, 6.2832f);
                dmg.intensity = 0.8f;
                dmg.timer = 1.5f;
                dmg.maxTime = 1.5f;
                m_damageIndicators.push_back(dmg);
            }
            ImGui::SameLine();

            if (Spark::Ui::IconButton("SimHit", ICON_FA_CROSSHAIRS, "Simulate hit marker"))
            {
                m_hitMarkerTimer = 0.3f;
                m_hitMarkerHeadshot = (((int)(m_totalTime * 10)) % 3 == 0);
            }
        }

        Spark::Ui::ToolbarSeparator();

        if (Spark::Ui::IconButton("SyncCam", ICON_FA_VIDEO, "Sync preview pose from scene Camera", false,
                                  m_world != nullptr))
        {
            SyncFromSceneCamera();
        }
        ImGui::SameLine();

        if (Spark::Ui::IconButton("Maximize", m_maximized ? ICON_FA_COMPRESS : ICON_FA_EXPAND,
                                  m_maximized ? "Restore" : "Maximize", m_maximized))
        {
            m_maximized = !m_maximized;
        }

        Spark::Ui::EndPanelToolbar();
    }

    ImVec2 GameViewPanel::GetConstrainedViewportSize(const ImVec2& available) const
    {
        if (available.x <= 1.0f || available.y <= 1.0f)
        {
            return available;
        }
        if (m_resolution)
        {
            const auto size = kDevicePreviews[m_resolution].Fit(available.x, available.y);
            return ImVec2(size[0], size[1]);
        }
        if (!m_lockAspectRatio)
        {
            return available;
        }
        return ImVec2(std::min(available.x, available.y * m_aspectRatio),
                      std::min(available.y, available.x / m_aspectRatio));
    }

    void GameViewPanel::HandleInput(float deltaTime)
    {
        if (!m_fpsHUDPreviewAvailable)
        {
            m_isCursorCaptured = false;
            return;
        }

        ImGuiIO& io = ImGui::GetIO();
        bool isWindowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        bool isWindowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);

        // Click inside the game view to capture cursor
        if (m_isPlaying && isWindowHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_isCursorCaptured)
        {
            // Only capture if the click is below the toolbar area (not on toolbar widgets)
            if (!io.WantCaptureMouse || isWindowFocused)
            {
                m_isCursorCaptured = true;
                SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Game View cursor captured");
            }
        }

        // Escape releases cursor capture
        if (m_isCursorCaptured && ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            m_isCursorCaptured = false;
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Game View cursor released (Escape)");
        }

        // Release capture if window loses focus
        if (m_isCursorCaptured && !isWindowFocused)
        {
            m_isCursorCaptured = false;
        }

        if (!m_isCursorCaptured)
        {
            return;
        }

        // --- Mouse look ---
        ImVec2 mouseDelta = io.MouseDelta;
        m_cameraYaw += mouseDelta.x * m_mouseSensitivity;
        m_cameraPitch -= mouseDelta.y * m_mouseSensitivity;

        // Clamp pitch to avoid gimbal lock
        if (m_cameraPitch > 1.5f)
        {
            m_cameraPitch = 1.5f;
        }
        if (m_cameraPitch < -1.5f)
        {
            m_cameraPitch = -1.5f;
        }

        // Update player angle for minimap
        m_playerAngle = m_cameraYaw;

        // --- WASD movement ---
        float cosP = cosf(m_cameraPitch);
        float forwardX = cosP * sinf(m_cameraYaw);
        float forwardY = sinf(m_cameraPitch);
        float forwardZ = cosP * cosf(m_cameraYaw);

        float rightX = cosf(m_cameraYaw);
        float rightZ = -sinf(m_cameraYaw);

        float speed = m_moveSpeed * deltaTime;

        // Shift to sprint
        if (ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift))
        {
            speed *= 2.0f;
            m_stamina = std::max(0.0f, m_stamina - 20.0f * deltaTime);
        }

        float dx = 0.0f, dy = 0.0f, dz = 0.0f;

        if (ImGui::IsKeyDown(ImGuiKey_W))
        {
            dx += forwardX * speed;
            dy += forwardY * speed;
            dz += forwardZ * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_S))
        {
            dx -= forwardX * speed;
            dy -= forwardY * speed;
            dz -= forwardZ * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_A))
        {
            dx -= rightX * speed;
            dz -= rightZ * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_D))
        {
            dx += rightX * speed;
            dz += rightZ * speed;
        }

        // Space / Ctrl for up / down
        if (ImGui::IsKeyDown(ImGuiKey_Space))
        {
            dy += speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_LeftCtrl))
        {
            dy -= speed;
        }

        m_cameraPosX += dx;
        m_cameraPosY += dy;
        m_cameraPosZ += dz;

        // The fly camera stays panel-local. Writing it into the document camera's
        // Transform would let a play session silently move the authored camera,
        // and "Keep Changes" would then persist a move the user never made.

        // Simulate reload on R key
        if (ImGui::IsKeyPressed(ImGuiKey_R) && !m_isReloading && m_ammo < m_maxAmmo)
        {
            m_isReloading = true;
            m_reloadProgress = 0.0f;
        }

        // Simulate weapon switch on 1-5 keys
        for (int i = 0; i < 5; i++)
        {
            ImGuiKey key = static_cast<ImGuiKey>(static_cast<int>(ImGuiKey_1) + i);
            if (ImGui::IsKeyPressed(key))
            {
                m_currentWeaponSlot = i + 1;
                static const char* weaponNames[] = {"Pistol", "Shotgun", "Assault Rifle", "Sniper Rifle",
                                                    "Rocket Launcher"};
                m_currentWeaponName = weaponNames[i];
                m_weaponSwitchTimer = 2.0f;
                m_weaponSwitchName = m_currentWeaponName;
                m_weaponSwitchSlot = i + 1;
                SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Game View weapon switched to slot %d: %s", i + 1,
                                weaponNames[i]);
            }
        }

        // Tab toggles scoreboard
        if (ImGui::IsKeyDown(ImGuiKey_Tab))
        {
            m_showScoreboard = true;
        }
        else
        {
            m_showScoreboard = false;
        }

        // Simulate firing on left click
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !m_isReloading && m_ammo > 0)
        {
            if (fmod(m_totalTime, 0.12f) < deltaTime)
            {
                m_ammo = std::max(0, m_ammo - 1);
                m_hitMarkerTimer = 0.15f;
                m_hitMarkerHeadshot = false;
            }
        }
    }

    void GameViewPanel::RenderViewportChrome(const ImVec2& pos, const ImVec2& viewportSize, bool hasActiveCamera,
                                             float activeCameraFov) const
    {
        if (viewportSize.x < Spark::Ui::Px(260.0f) || viewportSize.y < Spark::Ui::Px(110.0f))
        {
            return;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 maxPos(pos.x + viewportSize.x, pos.y + viewportSize.y);

        // Studio top bezel gradient & razor-sharp 1px inner viewport frame (matches SceneViewPanel)
        drawList->AddRectFilledMultiColor(
            pos, ImVec2(maxPos.x, pos.y + Spark::Ui::Px(26.0f)), Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.34f),
            Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.34f), Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.0f),
            Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.0f));
        drawList->AddRect(pos, maxPos, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.90f));

        // Top-left studio HUD pills (when FPS HUD stats aren't occupying top-left)
        if (!IsFPSHUDPreviewEnabled() || !m_showStats)
        {
            const Spark::Ui::ScopedFont smallFont(Spark::Ui::FontRole::Small);
            const float margin = Spark::Ui::Px(10.0f);
            const ImVec2 pad = Spark::Ui::Px2(8.0f, 3.5f);
            const float gap = Spark::Ui::Px(5.0f);
            float cursorX = pos.x + margin;
            const float topY = pos.y + margin;

            const auto drawPill = [&](const char* text, Spark::Ui::Role ink, bool highlighted)
            {
                const ImVec2 ts = ImGui::CalcTextSize(text);
                const ImVec2 pMin(cursorX, topY);
                const ImVec2 pMax(cursorX + ts.x + pad.x * 2.0f, topY + ts.y + pad.y * 2.0f);
                drawList->AddRectFilled(
                    pMin, pMax,
                    Spark::Ui::Col(highlighted ? Spark::Ui::Role::SurfaceSelected : Spark::Ui::Role::SurfaceSunken,
                                   0.86f),
                    Spark::Ui::Px(4.0f));
                drawList->AddRect(
                    pMin, pMax,
                    Spark::Ui::Col(highlighted ? Spark::Ui::Role::AccentFill : Spark::Ui::Role::BorderSubtle,
                                   highlighted ? 0.85f : 0.75f),
                    Spark::Ui::Px(4.0f));
                drawList->AddText(ImVec2(pMin.x + pad.x, pMin.y + pad.y), Spark::Ui::Col(ink), text);
                cursorX = pMax.x + gap;
            };

            char camChip[64] = {};
            if (hasActiveCamera)
            {
                std::snprintf(camChip, sizeof(camChip), ICON_FA_VIDEO "  Main Camera · %.0f deg",
                              static_cast<double>(activeCameraFov));
                drawPill(camChip, Spark::Ui::Role::TextPrimary, false);
            }
            else
            {
                std::snprintf(camChip, sizeof(camChip), "%s  No Scene Camera",
                              Spark::Ui::StatusGlyph(Spark::Ui::Status::Warning));
                drawPill(camChip, Spark::Ui::Role::WarningText, false);
            }

            char resChip[96] = {};
            std::snprintf(resChip, sizeof(resChip), "%s%s  (%dx%d)", kDevicePreviews[m_resolution].name,
                          !m_resolution && m_lockAspectRatio ? " 16:9" : "", static_cast<int>(viewportSize.x),
                          static_cast<int>(viewportSize.y));
            drawPill(resChip, Spark::Ui::Role::TextSecondary, false);

            drawPill(m_isPlaying ? ICON_FA_PLAY "  PREVIEW" : "STANDBY",
                     m_isPlaying ? Spark::Ui::Role::AccentText : Spark::Ui::Role::TextSecondary, m_isPlaying);
        }

        // Bottom-left telemetry pill when simulated FPS health bars are inactive
        if (!IsFPSHUDPreviewEnabled())
        {
            const Spark::Ui::ScopedFont monoSmall(Spark::Ui::FontRole::MonoSmall);
            char telemetry[128] = {};
            std::snprintf(telemetry, sizeof(telemetry), "Cam XYZ (%.1f, %.1f, %.1f)  |  Output %.0fx%.0f",
                          static_cast<double>(m_cameraPosX), static_cast<double>(m_cameraPosY),
                          static_cast<double>(m_cameraPosZ), static_cast<double>(viewportSize.x),
                          static_cast<double>(viewportSize.y));
            const ImVec2 ts = ImGui::CalcTextSize(telemetry);
            const ImVec2 pad = Spark::Ui::Px2(9.0f, 4.0f);
            const float margin = Spark::Ui::Px(10.0f);
            const ImVec2 boxMin(pos.x + margin, maxPos.y - margin - ts.y - pad.y * 2.0f);
            const ImVec2 boxMax(boxMin.x + ts.x + pad.x * 2.0f, boxMin.y + ts.y + pad.y * 2.0f);
            drawList->AddRectFilled(boxMin, boxMax, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.84f),
                                    Spark::Ui::Px(4.0f));
            drawList->AddRect(boxMin, boxMax, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.82f),
                              Spark::Ui::Px(4.0f));
            drawList->AddText(ImVec2(boxMin.x + pad.x, boxMin.y + pad.y),
                              Spark::Ui::Col(Spark::Ui::Role::TextSecondary), telemetry);
        }
    }

    void GameViewPanel::RenderGameContent()
    {
        ImVec2 available = ImGui::GetContentRegionAvail();
        if (available.x <= 0 || available.y <= 0)
        {
            StopCapture();
            return;
        }

        SPARK_LOG_ONCE(Spark::LogLevel::Info, Spark::LogCategory::Editor, "Game View rendering first frame (%.0fx%.0f)",
                       available.x, available.y);

        ImVec2 viewportSize = GetConstrainedViewportSize(available);
        if (m_recording)
        {
            const float scale = std::min(available.x / static_cast<float>(m_output.width),
                                         available.y / static_cast<float>(m_output.height));
            viewportSize = ImVec2(scale * m_output.width, scale * m_output.height);
        }

        // Center the viewport if constrained
        ImVec2 cursorPos = ImGui::GetCursorScreenPos();
        float offsetX = (available.x - viewportSize.x) * 0.5f;
        float offsetY = (available.y - viewportSize.y) * 0.5f;
        ImVec2 pos(cursorPos.x + offsetX, cursorPos.y + offsetY);

        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // Studio sunken letterbox bars if viewport is aspect-constrained inside the dock
        if (offsetX > 0.5f || offsetY > 0.5f)
        {
            drawList->AddRectFilled(cursorPos, ImVec2(cursorPos.x + available.x, cursorPos.y + available.y),
                                    Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken));
        }

        bool hasActiveCamera = false;
        float activeCameraFov = 60.0f;
        if (m_world)
        {
            auto cameras = m_world->GetRegistry().view<::Transform, ::Camera>();
            for (EntityID entity : cameras)
            {
                const auto& cam = cameras.get<::Camera>(entity);
                if (!hasActiveCamera || cam.isMainCamera)
                {
                    hasActiveCamera = true;
                    activeCameraFov = std::clamp(std::isfinite(cam.fov) ? cam.fov : 60.0f, 10.0f, 160.0f);
                    if (cam.isMainCamera)
                    {
                        break;
                    }
                }
            }
        }

        bool renderedWorld = false;
#ifdef _WIN32
        const int width =
            m_recording ? static_cast<int>(m_output.width) : std::max(1, static_cast<int>(viewportSize.x));
        const int height =
            m_recording ? static_cast<int>(m_output.height) : std::max(1, static_cast<int>(viewportSize.y));
        renderedWorld = RenderWorldToTexture(width, height);
        SubmitCaptureFrame(renderedWorld);
        if (renderedWorld && m_srv)
        {
            ImGui::SetCursorScreenPos(pos);
            ImGui::Image(reinterpret_cast<ImTextureID>(m_srv.Get()), viewportSize);
        }
#endif

        // Keep a useful studio preview stage when a scene has no main camera or graphics is unavailable.
        if (!renderedWorld)
        {
            const ImVec2 maxPos(pos.x + viewportSize.x, pos.y + viewportSize.y);
            drawList->AddRectFilled(pos, maxPos, GameHudPreviewPalette.backdrop);

            // Smooth hardware-interpolated sky dome gradient (replaces 500+ individual line draws)
            const float horizonY = viewportSize.y * 0.55f;
            const float groundY = pos.y + horizonY;
            drawList->AddRectFilledMultiColor(pos, ImVec2(maxPos.x, groundY), GameHudPreviewPalette.skyZenith,
                                              GameHudPreviewPalette.skyZenith, GameHudPreviewPalette.skyHorizon,
                                              GameHudPreviewPalette.skyHorizon);

            // Ground plane
            drawList->AddRectFilled(ImVec2(pos.x, groundY), maxPos, GameHudPreviewPalette.ground);

            // Perspective grid on ground (clipped cleanly to the constrained viewport rectangle)
            drawList->PushClipRect(pos, maxPos, true);
            const float cx = pos.x + viewportSize.x * 0.5f;
            for (int i = -15; i <= 15; i++)
            {
                const float spread = static_cast<float>(i) * viewportSize.x * 0.06f;
                const float topX = cx + spread * 0.1f;
                const float bottomX = cx + spread;
                drawList->AddLine(ImVec2(topX, groundY), ImVec2(bottomX, maxPos.y), GameHudPreviewPalette.groundGrid);
            }
            for (int i = 1; i <= 8; i++)
            {
                const float t = static_cast<float>(i) / 8.0f;
                const float y = groundY + t * (viewportSize.y - horizonY);
                drawList->AddLine(ImVec2(pos.x, y), ImVec2(maxPos.x, y),
                                  FadeHud(GameHudPreviewPalette.groundGrid, 1.0f - t * 0.5f));
            }

            // Distant architectural silhouettes
            const float structY = groundY - Spark::Ui::Px(2.0f);
            for (int i = 0; i < 5; i++)
            {
                const float sx = pos.x + viewportSize.x * (0.1f + static_cast<float>(i) * 0.19f);
                const float sw = Spark::Ui::Px(30.0f + static_cast<float>((i * 17) % 40));
                const float sh = Spark::Ui::Px(16.0f + static_cast<float>((i * 23) % 30));
                drawList->AddRectFilled(ImVec2(sx, structY - sh), ImVec2(sx + sw, structY),
                                        GameHudPreviewPalette.structure);
            }
            drawList->PopClipRect();
        }

        drawList->PushClipRect(pos, ImVec2(pos.x + viewportSize.x, pos.y + viewportSize.y), true);
        RenderViewportChrome(pos, viewportSize, hasActiveCamera, activeCameraFov);

        // Studio status pill overlay — preserves verified non-gameplay disclosure copy with crisp legibility
        if (!m_isCursorCaptured)
        {
            const char* label = !m_isPlaying               ? ICON_FA_PLAY "  State preview only (no gameplay)"
                                : m_fpsHUDPreviewAvailable ? ICON_FA_GAMEPAD "  Click for simulated HUD input"
                                                           : ICON_FA_GAMEPAD "  Scene preview active";
            const char* subHint = ShouldShowInputCaptureHint() ? "Click the viewport to capture input"
                                  : (!m_isPlaying)             ? "Press F5 to play"
                                                               : nullptr;

            const ImVec2 labelSize = ImGui::CalcTextSize(label);
            ImVec2 hintSize(0.0f, 0.0f);
            if (subHint != nullptr)
            {
                const Spark::Ui::ScopedFont smallFont(Spark::Ui::FontRole::Small);
                hintSize = ImGui::CalcTextSize(subHint);
            }

            const ImVec2 cardPad = Spark::Ui::Px2(12.0f, 7.0f);
            const float lineGap = subHint != nullptr ? Spark::Ui::Px(3.0f) : 0.0f;
            const float cardW = std::max(labelSize.x, hintSize.x) + cardPad.x * 2.0f;
            const float cardH = labelSize.y + (subHint != nullptr ? (lineGap + hintSize.y) : 0.0f) + cardPad.y * 2.0f;

            // Anchor unobtrusively near bottom-center when rendering live 3D geometry so the scene camera view
            // stays unobstructed; center when displaying the fallback stage.
            const float centerY = renderedWorld ? (pos.y + viewportSize.y - cardH - Spark::Ui::Px(14.0f))
                                                : (pos.y + (viewportSize.y - cardH) * 0.5f);
            const ImVec2 cardMin(pos.x + (viewportSize.x - cardW) * 0.5f,
                                 std::max(pos.y + Spark::Ui::Px(8.0f), centerY));
            const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);

            drawList->AddRectFilled(cardMin, cardMax, Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.88f),
                                    Spark::Ui::Px(5.0f));
            drawList->AddRect(cardMin, cardMax, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.90f),
                              Spark::Ui::Px(5.0f));
            drawList->AddText(ImVec2(cardMin.x + (cardW - labelSize.x) * 0.5f, cardMin.y + cardPad.y),
                              Spark::Ui::Col(Spark::Ui::Role::TextPrimary), label);

            if (subHint != nullptr)
            {
                const Spark::Ui::ScopedFont smallFont(Spark::Ui::FontRole::Small);
                drawList->AddText(
                    ImVec2(cardMin.x + (cardW - hintSize.x) * 0.5f, cardMin.y + cardPad.y + labelSize.y + lineGap),
                    Spark::Ui::Col(Spark::Ui::Role::TextSecondary), subHint);
            }
        }
        else if (ShouldShowInputReleaseHint())
        {
            const char* hint = "Press ESC to release cursor";
            const ImVec2 hintSize = ImGui::CalcTextSize(hint);
            const ImVec2 pad = Spark::Ui::Px2(8.0f, 4.0f);
            const ImVec2 hintPos(pos.x + (viewportSize.x - hintSize.x) * 0.5f, pos.y + Spark::Ui::Px(12.0f));
            drawList->AddRectFilled(ImVec2(hintPos.x - pad.x, hintPos.y - pad.y),
                                    ImVec2(hintPos.x + hintSize.x + pad.x, hintPos.y + hintSize.y + pad.y),
                                    Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.86f), Spark::Ui::Px(4.0f));
            drawList->AddRect(ImVec2(hintPos.x - pad.x, hintPos.y - pad.y),
                              ImVec2(hintPos.x + hintSize.x + pad.x, hintPos.y + hintSize.y + pad.y),
                              Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.85f), Spark::Ui::Px(4.0f));
            drawList->AddText(hintPos, Spark::Ui::Col(Spark::Ui::Role::TextPrimary), hint);
        }

        // FPS HUD overlay
        if (IsFPSHUDPreviewEnabled())
        {
            RenderFPSHUD(pos, viewportSize);
        }

        if (m_resolution && m_safeFrame)
        {
            const auto& device = kDevicePreviews[m_resolution];
            const float dx = device.safeX * viewportSize.x, dy = device.safeY * viewportSize.y;
            drawList->AddRect(ImVec2(pos.x + dx, pos.y + dy),
                              ImVec2(pos.x + viewportSize.x - dx, pos.y + viewportSize.y - dy),
                              Spark::Ui::Col(Spark::Ui::Role::AccentText), 0.f, 0, Spark::Ui::Px(1.5f));
        }
        drawList->PopClipRect();

        // Advance past the available panel area.
        ImGui::SetCursorScreenPos(ImVec2(cursorPos.x, cursorPos.y + available.y));
        ImGui::Dummy(ImVec2(available.x, 0));
    }

    void GameViewPanel::RenderFPSHUD(const ImVec2& areaMin, const ImVec2& areaSize)
    {
        // The HUD lays out over the panel's content area (below the toolbar), so it no longer
        // guesses a fixed toolbar height that would be wrong at other fonts or UI scales.
        const ImVec2 winPos = areaMin;
        const ImVec2 winSize = areaSize;
        const float pad = Spark::Ui::Px(14.0f);

        float contentTop = winPos.y;
        float contentH = winSize.y;
        float contentCX = winPos.x + winSize.x * 0.5f;
        float contentCY = contentTop + contentH * 0.5f;

        // === Provenance banner ===
        // Every readout below is generated by this panel, not by a running game
        // module. Say so on screen so the HUD is never read as live game state.
        {
            // The banner is editor chrome, not HUD art: it uses the theme's warning status
            // (glyph + text, never colour alone).
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const std::string banner =
                std::string(Spark::Ui::StatusGlyph(Spark::Ui::Status::Warning)) + "  SIMULATED HUD - not game data";
            const ImVec2 bannerSize = ImGui::CalcTextSize(banner.c_str());
            const ImVec2 bannerPad = Spark::Ui::Px2(6.0f, 2.0f);
            const ImVec2 bannerPos(contentCX - bannerSize.x * 0.5f, contentTop + bannerPad.y);
            dl->AddRectFilled(
                ImVec2(bannerPos.x - bannerPad.x, bannerPos.y - bannerPad.y),
                ImVec2(bannerPos.x + bannerSize.x + bannerPad.x, bannerPos.y + bannerSize.y + bannerPad.y),
                Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.9f), Spark::Ui::Px(3.0f));
            dl->AddText(bannerPos, Spark::Ui::Col(Spark::Ui::Role::WarningText), banner.c_str());
        }

        // === Crosshair ===
        if (m_showCrosshair)
        {
            RenderCrosshair(contentCX, contentCY);
        }

        // === Hit Marker ===
        if (m_hitMarkerTimer > 0.0f)
        {
            RenderHitMarker(contentCX, contentCY);
        }

        // === Low Health Vignette ===
        if (m_vignetteIntensity > 0.01f)
        {
            RenderLowHealthVignette(winPos.x, contentTop, winSize.x, contentH);
        }

        // === Damage Indicators ===
        if (m_showDamageIndicators && !m_damageIndicators.empty())
        {
            RenderDamageIndicators(contentCX, contentCY, std::min(winSize.x, contentH) * 0.3f);
        }

        // === Health & Armor Bars (bottom-left) ===
        float barAreaW = Spark::Ui::Px(240.0f);
        float barBaseX = winPos.x + pad;
        float barBaseY = winPos.y + winSize.y - pad;
        RenderHealthArmorBars(barBaseX, barBaseY, barAreaW);

        // === Ammo Display (bottom-right) ===
        float ammoX = winPos.x + winSize.x - pad;
        float ammoY = winPos.y + winSize.y - pad;
        RenderAmmoDisplay(ammoX, ammoY);

        // === Weapon Info (bottom-right, above ammo) ===
        RenderWeaponInfo(ammoX, ammoY - Spark::Ui::Px(58.0f));

        // === Minimap (top-right) ===
        if (m_showMinimap)
        {
            float mapSize = std::min(Spark::Ui::Px(140.0f), winSize.x * 0.15f);
            RenderMinimap(winPos.x + winSize.x - pad - mapSize, contentTop + pad, mapSize);
        }

        // === Kill Feed (top-right, below minimap) ===
        if (m_showKillFeed && !m_killFeed.empty())
        {
            float feedY = contentTop + pad + (m_showMinimap ? Spark::Ui::Px(160.0f) : 0.0f);
            RenderKillFeed(winPos.x + winSize.x - pad, feedY);
        }

        // === Objective Bar (top-center) ===
        const float objHalfW = Spark::Ui::Px(150.0f);
        RenderObjectiveBar(contentCX - objHalfW, contentTop + pad + Spark::Ui::Px(22.0f), objHalfW * 2.0f);

        // === Interaction Prompt (center-bottom) ===
        m_showInteraction = ((int)(m_totalTime * 0.5f) % 3 == 0);
        if (m_showInteraction)
        {
            RenderInteractionPrompt(contentCX, contentCY + contentH * 0.25f);
        }

        // === Scoreboard Overlay ===
        if (m_showScoreboard)
        {
            float sbW = std::min(Spark::Ui::Px(500.0f), winSize.x * 0.7f);
            float sbH = std::min(Spark::Ui::Px(300.0f), contentH * 0.6f);
            RenderScoreboard(contentCX, contentCY, sbW, sbH);
        }

        // === Stats overlay (top-left) ===
        if (m_showStats)
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            char stats[128];
            snprintf(stats, sizeof(stats),
                     "HP: %.0f/%.0f  ARM: %.0f  STM: %.0f\nAmmo: %d/%d (+%d)\nPos: %.1f, %.1f, %.1f", m_health,
                     m_maxHealth, m_armor, m_stamina, m_ammo, m_maxAmmo, m_reserveAmmo, m_cameraPosX, m_cameraPosY,
                     m_cameraPosZ);
            ImVec2 statPos(winPos.x + pad, contentTop + pad);
            const ImVec2 statsSize = ImGui::CalcTextSize(stats);
            dl->AddRectFilled(statPos, ImVec2(statPos.x + statsSize.x + 12, statPos.y + statsSize.y + 8),
                              GameHudPreviewPalette.panelBg, 4.0f);
            dl->AddText(ImVec2(statPos.x + 6, statPos.y + 4), GameHudPreviewPalette.statsText, stats);
        }
    }

    void GameViewPanel::RenderCrosshair(float cx, float cy)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float size = 14.0f;
        float gap = 4.0f;
        float thick = 2.0f;
        ImU32 col = GameHudPreviewPalette.crosshair;
        ImU32 colShadow = GameHudPreviewPalette.shadow;

        // Dynamic spread from movement simulation
        float spread = 2.0f * sinf(m_totalTime * 1.5f);
        spread = std::max(0.0f, spread);
        float g = gap + spread;

        // Shadow (offset)
        float off = 1.0f;
        dl->AddLine(ImVec2(cx - size + off, cy + off), ImVec2(cx - g + off, cy + off), colShadow, thick);
        dl->AddLine(ImVec2(cx + g + off, cy + off), ImVec2(cx + size + off, cy + off), colShadow, thick);
        dl->AddLine(ImVec2(cx + off, cy - size + off), ImVec2(cx + off, cy - g + off), colShadow, thick);
        dl->AddLine(ImVec2(cx + off, cy + g + off), ImVec2(cx + off, cy + size + off), colShadow, thick);

        // Main crosshair
        dl->AddLine(ImVec2(cx - size, cy), ImVec2(cx - g, cy), col, thick);
        dl->AddLine(ImVec2(cx + g, cy), ImVec2(cx + size, cy), col, thick);
        dl->AddLine(ImVec2(cx, cy - size), ImVec2(cx, cy - g), col, thick);
        dl->AddLine(ImVec2(cx, cy + g), ImVec2(cx, cy + size), col, thick);

        // Center dot
        dl->AddCircleFilled(ImVec2(cx, cy), 1.5f, col, 8);
    }

    void GameViewPanel::RenderHealthArmorBars(float baseX, float baseY, float width)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float barH = 14.0f;
        float spacing = 4.0f;

        // === Armor bar (above health) ===
        float armorY = baseY - barH * 2 - spacing * 3 - 16.0f;
        float armorPct = Clamp01(m_armor / m_maxArmor);
        if (m_armor > 0)
        {
            // Background
            dl->AddRectFilled(ImVec2(baseX, armorY), ImVec2(baseX + width, armorY + barH),
                              GameHudPreviewPalette.panelBg, 3.0f);
            // Border
            dl->AddRect(ImVec2(baseX, armorY), ImVec2(baseX + width, armorY + barH), GameHudPreviewPalette.armorBorder,
                        3.0f);
            // Fill
            dl->AddRectFilled(ImVec2(baseX + 2, armorY + 2),
                              ImVec2(baseX + 2 + (width - 4) * armorPct, armorY + barH - 2),
                              GameHudPreviewPalette.armorFill, 2.0f);
            // Icon + text
            char armorTxt[32];
            snprintf(armorTxt, sizeof(armorTxt), ICON_FA_SHIELD " %.0f", m_armor);
            dl->AddText(ImVec2(baseX + 4, armorY - 1), GameHudPreviewPalette.armorText, armorTxt);
        }

        // === Health bar ===
        float healthY = armorY + barH + spacing;
        float healthPct = Clamp01(m_health / m_maxHealth);

        ImU32 healthCol = healthPct > 0.5f    ? GameHudPreviewPalette.good
                          : healthPct > 0.25f ? GameHudPreviewPalette.warn
                                              : GameHudPreviewPalette.bad;

        // Background
        dl->AddRectFilled(ImVec2(baseX, healthY), ImVec2(baseX + width, healthY + barH), GameHudPreviewPalette.panelBg,
                          3.0f);
        // Border
        dl->AddRect(ImVec2(baseX, healthY), ImVec2(baseX + width, healthY + barH), GameHudPreviewPalette.healthBorder,
                    3.0f);
        // Fill with gradient effect
        dl->AddRectFilled(ImVec2(baseX + 2, healthY + 2),
                          ImVec2(baseX + 2 + (width - 4) * healthPct, healthY + barH - 2), healthCol, 2.0f);
        // Highlight stripe
        dl->AddRectFilled(ImVec2(baseX + 2, healthY + 2), ImVec2(baseX + 2 + (width - 4) * healthPct, healthY + 5),
                          GameHudPreviewPalette.healthHighlight, 2.0f);

        // Health text
        char healthTxt[32];
        snprintf(healthTxt, sizeof(healthTxt), ICON_FA_HEART " %.0f / %.0f", m_health, m_maxHealth);
        dl->AddText(ImVec2(baseX + 4, healthY - 1), GameHudPreviewPalette.textBright, healthTxt);

        // === Stamina bar (thin, below health) ===
        float stamY = healthY + barH + spacing;
        float stamPct = Clamp01(m_stamina / 100.0f);
        float stamH = 4.0f;
        dl->AddRectFilled(ImVec2(baseX, stamY), ImVec2(baseX + width, stamY + stamH),
                          GameHudPreviewPalette.staminaTrack, 2.0f);
        dl->AddRectFilled(ImVec2(baseX + 1, stamY + 1), ImVec2(baseX + 1 + (width - 2) * stamPct, stamY + stamH - 1),
                          GameHudPreviewPalette.staminaFill, 1.0f);
    }

    void GameViewPanel::RenderAmmoDisplay(float baseX, float baseY)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Ammo panel background
        float panelW = 160.0f;
        float panelH = 50.0f;
        float px = baseX - panelW;
        float py = baseY - panelH;

        dl->AddRectFilled(ImVec2(px, py), ImVec2(px + panelW, py + panelH), GameHudPreviewPalette.panelBg, 4.0f);
        dl->AddRect(ImVec2(px, py), ImVec2(px + panelW, py + panelH), GameHudPreviewPalette.panelBorder, 4.0f);

        // Ammo icon
        dl->AddText(ImVec2(px + 8, py + 6), GameHudPreviewPalette.ammoIcon, ICON_FA_CROSSHAIRS);

        // Current ammo
        char ammoMain[16];
        snprintf(ammoMain, sizeof(ammoMain), "%d", m_ammo);
        ImU32 ammoCol = m_ammo <= 5    ? WithHudAlpha(GameHudPreviewPalette.bad, 255)
                        : m_ammo <= 10 ? WithHudAlpha(GameHudPreviewPalette.warn, 255)
                                       : WithHudAlpha(GameHudPreviewPalette.textBright, 255);
        dl->AddText(ImVec2(px + 28, py + 4), ammoCol, ammoMain);

        // Separator
        dl->AddText(ImVec2(px + 62, py + 4), GameHudPreviewPalette.ammoSeparator, "/");

        // Max ammo
        char ammoMax[16];
        snprintf(ammoMax, sizeof(ammoMax), "%d", m_maxAmmo);
        dl->AddText(ImVec2(px + 72, py + 4), GameHudPreviewPalette.ammoMax, ammoMax);

        // Reserve ammo
        char reserveTxt[32];
        snprintf(reserveTxt, sizeof(reserveTxt), "+%d reserve", m_reserveAmmo);
        dl->AddText(ImVec2(px + 8, py + 22), GameHudPreviewPalette.ammoReserve, reserveTxt);

        // Reload progress bar
        if (m_isReloading)
        {
            float reloadY = py + panelH - 6;
            dl->AddRectFilled(ImVec2(px + 4, reloadY), ImVec2(px + panelW - 4, reloadY + 4),
                              GameHudPreviewPalette.reloadTrack, 2.0f);
            dl->AddRectFilled(ImVec2(px + 5, reloadY + 1),
                              ImVec2(px + 5 + (panelW - 10) * m_reloadProgress, reloadY + 3),
                              GameHudPreviewPalette.warn, 1.0f);
            dl->AddText(ImVec2(px + 8, py + 34), GameHudPreviewPalette.warn, "RELOADING...");
        }

        // Firing mode indicator
        if (!m_isReloading)
        {
            dl->AddText(ImVec2(px + 100, py + 22), GameHudPreviewPalette.fireMode, "AUTO");
        }
    }

    void GameViewPanel::RenderMinimap(float x, float y, float size)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Minimap background (circular)
        float cx = x + size * 0.5f;
        float cy = y + size * 0.5f;
        float radius = size * 0.5f;

        dl->AddCircleFilled(ImVec2(cx, cy), radius, GameHudPreviewPalette.mapBg, 32);
        dl->AddCircle(ImVec2(cx, cy), radius, GameHudPreviewPalette.mapRim, 32, 2.0f);
        dl->AddCircle(ImVec2(cx, cy), radius * 0.5f, GameHudPreviewPalette.mapRing, 32, 1.0f);

        // Grid lines
        dl->AddLine(ImVec2(cx - radius, cy), ImVec2(cx + radius, cy), GameHudPreviewPalette.mapGrid);
        dl->AddLine(ImVec2(cx, cy - radius), ImVec2(cx, cy + radius), GameHudPreviewPalette.mapGrid);

        // Cardinal directions
        dl->AddText(ImVec2(cx - 3, y + 2), GameHudPreviewPalette.mapNorth, "N");
        dl->AddText(ImVec2(cx - 3, y + size - 14), GameHudPreviewPalette.mapSouth, "S");

        // Player triangle (center, rotates)
        float pAngle = m_playerAngle;
        float triSize = 6.0f;
        ImVec2 p1(cx + sinf(pAngle) * triSize, cy - cosf(pAngle) * triSize);
        ImVec2 p2(cx + sinf(pAngle + 2.4f) * triSize * 0.6f, cy - cosf(pAngle + 2.4f) * triSize * 0.6f);
        ImVec2 p3(cx + sinf(pAngle - 2.4f) * triSize * 0.6f, cy - cosf(pAngle - 2.4f) * triSize * 0.6f);
        dl->AddTriangleFilled(p1, p2, p3, WithHudAlpha(GameHudPreviewPalette.accent, 240));
        dl->AddTriangle(p1, p2, p3, GameHudPreviewPalette.mapPlayerOutline, 1.5f);

        // Simulated blips
        float blipData[][3] = {
            {0.3f, 0.2f, 1.0f},
            {-0.2f, 0.4f, 1.0f},
            {0.1f, -0.3f, 2.0f},
            {-0.4f, -0.1f, 3.0f},
        };
        const ImU32 blipColors[] = {
            WithHudAlpha(GameHudPreviewPalette.bad, 200),
            WithHudAlpha(GameHudPreviewPalette.bad, 200),
            WithHudAlpha(GameHudPreviewPalette.good, 200),
            GameHudPreviewPalette.mapObjective,
        };

        for (int i = 0; i < 4; i++)
        {
            float bx = cx + blipData[i][0] * radius * 0.8f;
            float by = cy + blipData[i][1] * radius * 0.8f;
            float dist = sqrtf(blipData[i][0] * blipData[i][0] + blipData[i][1] * blipData[i][1]);
            if (dist < 1.0f)
            {
                dl->AddCircleFilled(ImVec2(bx, by), 3.0f, blipColors[i], 8);
                if (i == 3)
                {
                    float pulse = 0.5f + 0.5f * sinf(m_totalTime * 3.0f);
                    dl->AddCircle(ImVec2(bx, by), 5.0f + pulse * 3.0f,
                                  FadeHud(WithHudAlpha(GameHudPreviewPalette.mapObjective, 100), pulse), 12, 1.0f);
                }
            }
        }

        // Compass bearing at top
        char bearing[8];
        int degrees = ((int)(m_playerAngle * 57.2958f) % 360 + 360) % 360;
        snprintf(bearing, sizeof(bearing),
                 "%d"
                 "\xc2\xb0",
                 degrees);
        ImVec2 bearingSize = ImGui::CalcTextSize(bearing);
        dl->AddText(ImVec2(cx - bearingSize.x * 0.5f, y - 14), GameHudPreviewPalette.mapBearing, bearing);
    }

    void GameViewPanel::RenderDamageIndicators(float cx, float cy, float radius)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        for (const auto& dmg : m_damageIndicators)
        {
            float alpha = Clamp01(dmg.timer / dmg.maxTime);
            float a = dmg.angle;

            float arcLen = 0.4f;
            int segments = 8;
            ImU32 col = FadeHud(WithHudAlpha(GameHudPreviewPalette.bad, 200), alpha * dmg.intensity);

            float innerR = radius * 0.7f;
            float outerR = radius;

            for (int s = 0; s < segments; s++)
            {
                float t1 = a - arcLen * 0.5f + arcLen * s / segments;
                float t2 = a - arcLen * 0.5f + arcLen * (s + 1) / segments;

                ImVec2 p1(cx + cosf(t1) * innerR, cy + sinf(t1) * innerR);
                ImVec2 p2(cx + cosf(t2) * innerR, cy + sinf(t2) * innerR);
                ImVec2 p3(cx + cosf(t2) * outerR, cy + sinf(t2) * outerR);
                ImVec2 p4(cx + cosf(t1) * outerR, cy + sinf(t1) * outerR);

                dl->AddQuadFilled(p1, p2, p3, p4, col);
            }
        }
    }

    void GameViewPanel::RenderKillFeed(float x, float y)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float entryH = 20.0f;
        float yOff = 0.0f;

        for (const auto& entry : m_killFeed)
        {
            float alpha = Clamp01(entry.timer / 5.0f);
            if (entry.timer < 1.0f)
            {
                alpha = entry.timer;
            }

            char feedText[128];
            snprintf(feedText, sizeof(feedText), "%s %s%s %s", entry.killer.c_str(),
                     entry.headshot ? ICON_FA_BULLSEYE " " : "", entry.weapon.c_str(), entry.victim.c_str());

            ImVec2 textSize = ImGui::CalcTextSize(feedText);
            float bgX = x - textSize.x - 16;
            float bgY = y + yOff;

            dl->AddRectFilled(ImVec2(bgX, bgY), ImVec2(bgX + textSize.x + 12, bgY + entryH),
                              FadeHud(GameHudPreviewPalette.feedBg, alpha), 3.0f);

            if (entry.headshot)
            {
                dl->AddRectFilled(ImVec2(bgX, bgY), ImVec2(bgX + 3, bgY + entryH),
                                  FadeHud(WithHudAlpha(GameHudPreviewPalette.bad, 200), alpha), 3.0f);
            }

            ImU32 textCol = FadeHud(GameHudPreviewPalette.feedText, alpha);
            dl->AddText(ImVec2(bgX + 6, bgY + 2), textCol, feedText);

            yOff += entryH + 2.0f;
        }
    }

    void GameViewPanel::RenderHitMarker(float cx, float cy)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float alpha = Clamp01(m_hitMarkerTimer / 0.3f);
        float size = 10.0f + (1.0f - alpha) * 4.0f;
        float thick = 2.0f;

        ImU32 col = FadeHud(m_hitMarkerHeadshot ? WithHudAlpha(GameHudPreviewPalette.bad, 255)
                                                : GameHudPreviewPalette.hitMarker,
                            alpha);

        float inner = 3.0f;

        // X-shaped hit marker
        dl->AddLine(ImVec2(cx - size, cy - size), ImVec2(cx - inner, cy - inner), col, thick);
        dl->AddLine(ImVec2(cx + inner, cy - inner), ImVec2(cx + size, cy - size), col, thick);
        dl->AddLine(ImVec2(cx - size, cy + size), ImVec2(cx - inner, cy + inner), col, thick);
        dl->AddLine(ImVec2(cx + inner, cy + inner), ImVec2(cx + size, cy + size), col, thick);

        if (m_hitMarkerHeadshot && alpha > 0.5f)
        {
            const char* hsText = "HEADSHOT";
            ImVec2 hsSize = ImGui::CalcTextSize(hsText);
            dl->AddText(ImVec2(cx - hsSize.x * 0.5f, cy - size - 18),
                        FadeHud(WithHudAlpha(GameHudPreviewPalette.bad, 255), alpha), hsText);
        }
    }

    void GameViewPanel::RenderWeaponInfo(float x, float y)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float panelW = 160.0f;
        float panelH = 24.0f;
        float px = x - panelW;

        dl->AddRectFilled(ImVec2(px, y), ImVec2(px + panelW, y + panelH), GameHudPreviewPalette.panelBgSoft, 3.0f);

        char slotTxt[32];
        snprintf(slotTxt, sizeof(slotTxt), "[%d] %s", m_currentWeaponSlot, m_currentWeaponName.c_str());
        dl->AddText(ImVec2(px + 6, y + 4), GameHudPreviewPalette.weaponText, slotTxt);

        // Weapon slot dots (5 slots)
        float dotStartX = px + panelW - 60;
        for (int i = 1; i <= 5; i++)
        {
            float dx = dotStartX + (float)(i - 1) * 12.0f;
            float dy = y + panelH * 0.5f;
            ImU32 dotCol =
                (i == m_currentWeaponSlot) ? GameHudPreviewPalette.accent : GameHudPreviewPalette.weaponSlotIdle;
            dl->AddCircleFilled(ImVec2(dx, dy), 3.0f, dotCol, 8);
        }
    }

    void GameViewPanel::RenderObjectiveBar(float x, float y, float width)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float barH = 22.0f;

        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + barH), GameHudPreviewPalette.feedBg, 4.0f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + width, y + barH), GameHudPreviewPalette.panelBorder, 4.0f);

        float fillW = (width - 4) * Clamp01(m_objectiveProgress);
        dl->AddRectFilled(ImVec2(x + 2, y + 2), ImVec2(x + 2 + fillW, y + barH - 2),
                          GameHudPreviewPalette.objectiveFill, 2.0f);

        char objText[64];
        snprintf(objText, sizeof(objText), ICON_FA_BULLSEYE " %s — %.0f%%", m_objectiveText.c_str(),
                 m_objectiveProgress * 100.0f);
        ImVec2 textSize = ImGui::CalcTextSize(objText);
        dl->AddText(ImVec2(x + (width - textSize.x) * 0.5f, y + 3), WithHudAlpha(GameHudPreviewPalette.textBright, 220),
                    objText);
    }

    void GameViewPanel::RenderScoreboard(float cx, float cy, float width, float height)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float x = cx - width * 0.5f;
        float y = cy - height * 0.5f;

        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + height), GameHudPreviewPalette.scoreboardBg, 6.0f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + width, y + height), WithHudAlpha(GameHudPreviewPalette.accent, 150), 6.0f,
                    0, 2.0f);

        const char* title = "SCOREBOARD";
        ImVec2 titleSize = ImGui::CalcTextSize(title);
        dl->AddText(ImVec2(cx - titleSize.x * 0.5f, y + 8), WithHudAlpha(GameHudPreviewPalette.accent, 255), title);

        float headerY = y + 30;
        float colName = x + 12;
        float colK = x + width * 0.5f;
        float colD = x + width * 0.6f;
        float colScore = x + width * 0.72f;
        float colPing = x + width * 0.87f;

        dl->AddText(ImVec2(colName, headerY), GameHudPreviewPalette.scoreboardHeader, "Player");
        dl->AddText(ImVec2(colK, headerY), GameHudPreviewPalette.scoreboardHeader, "K");
        dl->AddText(ImVec2(colD, headerY), GameHudPreviewPalette.scoreboardHeader, "D");
        dl->AddText(ImVec2(colScore, headerY), GameHudPreviewPalette.scoreboardHeader, "Score");
        dl->AddText(ImVec2(colPing, headerY), GameHudPreviewPalette.scoreboardHeader, "Ping");

        dl->AddLine(ImVec2(x + 8, headerY + 16), ImVec2(x + width - 8, headerY + 16),
                    GameHudPreviewPalette.panelBorder);

        float rowY = headerY + 22;
        float rowH = 20.0f;

        for (size_t i = 0; i < m_scoreboardEntries.size() && rowY + rowH < y + height - 4; i++)
        {
            const auto& e = m_scoreboardEntries[i];

            if (e.isLocal)
            {
                dl->AddRectFilled(ImVec2(x + 4, rowY - 2), ImVec2(x + width - 4, rowY + rowH - 2),
                                  GameHudPreviewPalette.scoreboardLocalRow, 2.0f);
            }

            ImU32 textCol =
                e.isLocal ? GameHudPreviewPalette.scoreboardLocalText : GameHudPreviewPalette.scoreboardText;

            dl->AddText(ImVec2(colName, rowY), textCol, e.name.c_str());

            char buf[16];
            snprintf(buf, sizeof(buf), "%d", e.kills);
            dl->AddText(ImVec2(colK, rowY), textCol, buf);

            snprintf(buf, sizeof(buf), "%d", e.deaths);
            dl->AddText(ImVec2(colD, rowY), textCol, buf);

            snprintf(buf, sizeof(buf), "%d", e.score);
            dl->AddText(ImVec2(colScore, rowY), textCol, buf);

            ImU32 pingCol = e.ping < 50    ? WithHudAlpha(GameHudPreviewPalette.good, 200)
                            : e.ping < 100 ? WithHudAlpha(GameHudPreviewPalette.warn, 200)
                                           : WithHudAlpha(GameHudPreviewPalette.bad, 200);
            snprintf(buf, sizeof(buf), "%dms", e.ping);
            dl->AddText(ImVec2(colPing, rowY), pingCol, buf);

            rowY += rowH;
        }
    }

    void GameViewPanel::RenderLowHealthVignette(float x, float y, float w, float h)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        const float pulse = 0.7f + 0.3f * sinf(m_vignettePulse);
        const float intensity = Clamp01(m_vignetteIntensity * pulse);
        const ImU32 outerCol = FadeHud(GameHudPreviewPalette.vignette, intensity);
        const ImU32 innerCol = FadeHud(GameHudPreviewPalette.vignette, 0.0f);

        const float edgeW = w * 0.15f;
        const float edgeH = h * 0.10f;

        // Hardware-interpolated 4-edge gradient quads (replaces 600+ per-pixel line draws)
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + edgeW, y + h), outerCol, innerCol, innerCol, outerCol);
        dl->AddRectFilledMultiColor(ImVec2(x + w - edgeW, y), ImVec2(x + w, y + h), innerCol, outerCol, outerCol,
                                    innerCol);
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + edgeH), outerCol, outerCol, innerCol, innerCol);
        dl->AddRectFilledMultiColor(ImVec2(x, y + h - edgeH), ImVec2(x + w, y + h), innerCol, innerCol, outerCol,
                                    outerCol);
    }

    void GameViewPanel::RenderInteractionPrompt(float cx, float cy)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        float pulse = 0.7f + 0.3f * sinf(m_interactionPulse);

        const char* promptText = "[E] Pick up Shotgun";
        ImVec2 textSize = ImGui::CalcTextSize(promptText);

        float bgW = textSize.x + 20;
        float bgH = textSize.y + 12;
        float bgX = cx - bgW * 0.5f;
        float bgY = cy - bgH * 0.5f;

        dl->AddRectFilled(ImVec2(bgX, bgY), ImVec2(bgX + bgW, bgY + bgH), FadeHud(GameHudPreviewPalette.feedBg, pulse),
                          4.0f);
        dl->AddRect(ImVec2(bgX, bgY), ImVec2(bgX + bgW, bgY + bgH), FadeHud(GameHudPreviewPalette.promptBorder, pulse),
                    4.0f);

        dl->AddText(ImVec2(cx - textSize.x * 0.5f, bgY + 6),
                    FadeHud(WithHudAlpha(GameHudPreviewPalette.textBright, 220), pulse), promptText);
    }

} // namespace SparkEditor
