/**
 * @file GameViewPanel.h
 * @brief Game viewport panel with full FPS HUD preview
 * @author Spark Engine Team
 * @date 2025
 */

#pragma once

#include "../Core/EditorPanel.h"
#include "../Capture/GameViewRecorder.h"
#include "CinematicTimeline.h"
#include <chrono>
#include <functional>
#include <imgui.h>
#include <algorithm>
#include <string>
#include <vector>
#include <deque>

#ifdef _WIN32
#include <d3d11.h>
#include <wrl/client.h>
#include "Graphics/WorldBasicRenderer.h"
#endif

class GraphicsEngine;
class World;

namespace SparkEditor
{

    /** @brief In-editor game viewport with full FPS HUD preview and simulated player state. */
    class GameViewPanel : public EditorPanel
    {
      public:
        GameViewPanel();
        ~GameViewPanel() override = default;

        bool Initialize() override;
        void Update(float deltaTime) override;
        void Render() override;
        void Shutdown() override;
        bool HandleEvent(const std::string& eventType, void* eventData) override;

#ifdef _WIN32
        void SetDevice(ID3D11Device* device, ID3D11DeviceContext* context);
        void SetGraphics(GraphicsEngine* graphics) { m_graphics = graphics; }
#endif
        void SetWorld(World* world);
        std::optional<CinematicCameraPose> CaptureCamera() const;
        void PreviewCamera(std::optional<CinematicCameraPose> pose) { m_previewPose = pose; }
        void SetTimelineSource(std::function<std::optional<CinematicTimeline>()> source)
        {
            m_getTimeline = std::move(source);
        }
        void StopCapture();
        void QueueTake(std::string name, bool gif)
        {
            m_requestedTake = std::move(name);
            m_requestedGif = gif;
        }
        void RenderQueuedTakeFrame();
        CaptureStatus RecordingStatus() const { return m_recorder.Status(); }
        const std::string& RecordingError() const { return m_captureError; }
        void SetPlaying(bool playing)
        {
            m_isPlaying = playing;
            if (!playing)
                m_isCursorCaptured = false;
        }

        /** @brief Check if the game view is capturing input (cursor locked) */
        bool IsCursorCaptured() const { return m_isCursorCaptured; }

        /** @brief Elapsed HUD simulation time, exposed for diagnostics and regression tests. */
        float GetSimulationTime() const { return m_totalTime; }

        /**
         * @brief Enable the editor's legacy FPS HUD simulator for an FPS project.
         *
         * The overlay is an editor preview, not project-authored UI. Keeping it
         * disabled for other templates prevents FPS weapons, bots, and capture
         * objectives from leaking into otherwise unrelated game views.
         */
        void SetFPSHUDPreviewEnabled(bool enabled);
        void SetFPSHUDPreviewVisible(bool visible) { m_showHUD = m_fpsHUDPreviewAvailable && visible; }
        bool IsFPSHUDPreviewAvailable() const { return m_fpsHUDPreviewAvailable; }
        bool IsFPSHUDPreviewEnabled() const { return m_fpsHUDPreviewAvailable && m_showHUD; }
        enum class InputCaptureHint
        {
            None,
            Capture,
            Release
        };
        static InputCaptureHint ResolveInputCaptureHint(bool playing, bool previewAvailable, bool cursorCaptured)
        {
            if (!playing || !previewAvailable)
                return InputCaptureHint::None;
            return cursorCaptured ? InputCaptureHint::Release : InputCaptureHint::Capture;
        }
        InputCaptureHint GetInputCaptureHint() const
        {
            return ResolveInputCaptureHint(m_isPlaying, m_fpsHUDPreviewAvailable, m_isCursorCaptured);
        }
        bool ShouldShowInputCaptureHint() const { return GetInputCaptureHint() == InputCaptureHint::Capture; }
        bool ShouldShowInputReleaseHint() const { return GetInputCaptureHint() == InputCaptureHint::Release; }

      private:
        void CaptureControls();
        void CaptureMessage();
        void BeginCapture(CaptureFormat format, bool sequence);
        std::optional<CinematicCameraPose> m_previewPose;
        std::function<std::optional<CinematicTimeline>()> m_getTimeline;
        std::optional<CinematicTimeline> m_sequenceExport;
        GameViewRecorder m_recorder;
        CaptureSettings m_output{};
        std::chrono::steady_clock::time_point m_beginRecording{};
        std::string m_captureError;
        std::string m_requestedTake;
        bool m_requestedGif = false;
        bool m_recording = false;
        uint64_t m_frame = 0;
#ifdef _WIN32
        void SubmitCaptureFrame(bool rendered);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> m_readback;
#endif

        void RenderToolbar();
        void RenderGameContent();
        void RenderViewportChrome(const ImVec2& pos, const ImVec2& viewportSize, bool hasActiveCamera,
                                  float activeCameraFov) const;
        void SyncFromSceneCamera();
        /// @brief Draw the simulated FPS HUD over the content area starting at @p areaMin, @p areaSize large.
        void RenderFPSHUD(const ImVec2& areaMin, const ImVec2& areaSize);
        void HandleInput(float deltaTime);
        ImVec2 GetConstrainedViewportSize(const ImVec2& available) const;
        void RenderCrosshair(float cx, float cy);
        void RenderHealthArmorBars(float baseX, float baseY, float width);
        void RenderAmmoDisplay(float baseX, float baseY);
        void RenderMinimap(float x, float y, float size);
        void RenderDamageIndicators(float cx, float cy, float radius);
        void RenderKillFeed(float x, float y);
        void RenderHitMarker(float cx, float cy);
        void RenderWeaponInfo(float x, float y);
        void RenderObjectiveBar(float x, float y, float width);
        void RenderScoreboard(float cx, float cy, float width, float height);
        void RenderLowHealthVignette(float x, float y, float w, float h);
        void RenderInteractionPrompt(float cx, float cy);
        void ResetFPSHUDPreviewState();
#ifdef _WIN32
        void CreateRenderTexture(int width, int height);
        bool RenderWorldToTexture(int width, int height);
#endif

        int m_resolution = 0;
        bool m_safeFrame = false;
        bool m_lockAspectRatio = true;
        float m_aspectRatio = 16.0f / 9.0f;

        // HUD visibility
        bool m_fpsHUDPreviewAvailable = false;
        bool m_showHUD = false;
        bool m_showCrosshair = true;
        bool m_showStats = false;
        bool m_showMinimap = true;
        bool m_showKillFeed = true;
        bool m_showDamageIndicators = true;
        bool m_showScoreboard = false;
        bool m_maximized = false;

        // Simulated player state
        float m_health = 85.0f;                            ///< Current player health for HUD preview.
        float m_maxHealth = 100.0f;                        ///< Max health.
        float m_armor = 60.0f;                             ///< Current armor.
        float m_maxArmor = 100.0f;                         ///< Max armor.
        float m_stamina = 100.0f;                          ///< Current stamina.
        int m_ammo = 24;                                   ///< Rounds remaining in magazine.
        int m_maxAmmo = 30;                                ///< Magazine capacity.
        int m_reserveAmmo = 90;                            ///< Reserve ammo pool.
        int m_currentWeaponSlot = 2;                       ///< Active weapon slot index.
        std::string m_currentWeaponName = "Assault Rifle"; ///< Display name.
        bool m_isReloading = false;                        ///< Whether reload animation is playing.
        float m_reloadProgress = 0.0f;                     ///< Reload progress [0, 1].

        // Kill feed simulation
        struct SimKillFeedEntry
        {
            std::string killer; ///< Killer player name.
            std::string victim; ///< Victim player name.
            std::string weapon; ///< Weapon used for the kill.
            bool headshot;      ///< Whether it was a headshot.
            float timer;        ///< Time remaining before the entry fades out.
        };
        std::deque<SimKillFeedEntry> m_killFeed; ///< Active kill feed entries.
        float m_killFeedSpawnTimer = 0.0f;       ///< Timer for spawning simulated kills.

        // Damage indicators
        struct SimDamageIndicator
        {
            float angle;     ///< Direction the damage came from (radians).
            float intensity; ///< Visual intensity [0, 1].
            float timer;     ///< Time remaining before fade-out.
            float maxTime;   ///< Total display duration.
        };
        std::vector<SimDamageIndicator> m_damageIndicators; ///< Active damage direction indicators.
        float m_damageSpawnTimer = 0.0f;                    ///< Timer for spawning simulated damage.

        // Hit marker
        float m_hitMarkerTimer = 0.0f;
        bool m_hitMarkerHeadshot = false;

        // Low health vignette
        float m_vignetteIntensity = 0.0f;
        float m_vignettePulse = 0.0f;

        // Weapon switch display
        float m_weaponSwitchTimer = 0.0f;
        std::string m_weaponSwitchName;
        int m_weaponSwitchSlot = 0;

        // Objective
        float m_objectiveProgress = 0.65f;
        std::string m_objectiveText = "Capture Point A";

        // Interaction prompt
        bool m_showInteraction = false;
        float m_interactionPulse = 0.0f;

        // Scoreboard entries
        struct SimScoreEntry
        {
            std::string name;               ///< Player name.
            int kills, deaths, score, ping; ///< Stats columns.
            bool isLocal;                   ///< True for the local player (highlighted).
        };
        std::vector<SimScoreEntry> m_scoreboardEntries;

        // Minimap
        float m_playerAngle = 0.0f; // Simulated rotation

        // Timers
        float m_totalTime = 0.0f;

        // Input state
        bool m_isCursorCaptured = false;
        bool m_isPlaying = false;
        float m_cameraYaw = 0.0f;
        float m_cameraPitch = 0.0f;
        float m_cameraPosX = 128.5f;
        float m_cameraPosY = 1.0f;
        float m_cameraPosZ = 64.2f;
        float m_moveSpeed = 5.0f;
        float m_mouseSensitivity = 0.003f;
        float m_lastDeltaTime = 0.016f;

        World* m_world = nullptr; ///< Non-owning live editor document.
#ifdef _WIN32
        Microsoft::WRL::ComPtr<ID3D11Device> m_device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> m_renderTarget;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> m_depthTexture;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_dsv;
        GraphicsEngine* m_graphics = nullptr; ///< Non-owning editor renderer.
        Spark::WorldMeshCache m_meshCache;
        int m_renderTextureWidth = 0;
        int m_renderTextureHeight = 0;
#endif
    };

} // namespace SparkEditor
