/**
 * @file SceneViewPanel.h
 * @brief Scene view panel for 3D scene rendering in the Spark Engine Editor
 * @author Spark Engine Team
 * @date 2025
 */

#pragma once

#include "../Core/EditorPanel.h"
#include "ViewportHud.h"
#include "SceneSelection.h"
#include "../Communication/CollaborativeEditSession.h"
#include "Engine/ECS/Components.h"
#ifdef _WIN32
#include <d3d11.h>
#include <wrl/client.h>
#include "Graphics/WorldBasicRenderer.h"
#else
#include "Core/Platform.h"
#endif
#include <memory>

using Microsoft::WRL::ComPtr;

class GraphicsEngine;
class World;

namespace SparkEditor
{
    class EditorUI;

    /**
 * @brief Scene view panel
 * 
 * Renders the 3D scene with editor controls, gizmos, and selection.
 */
    class SceneViewPanel : public EditorPanel
    {
      public:
        /// @brief Viewport transform tool. The toolbar buttons, the W/E/R hotkeys and
        /// the command palette all drive this one value through SetGizmoMode().
        using GizmoMode = ViewportTool;

        /**
     * @brief Constructor
     */
        SceneViewPanel();

        /**
     * @brief Destructor
     */
        ~SceneViewPanel() override;

        /**
     * @brief Initialize the scene view panel
     * @return true if initialization succeeded
     */
        bool Initialize() override;

        /**
     * @brief Update scene view panel
     * @param deltaTime Time elapsed since last update
     */
        void Update(float deltaTime) override;

        /**
     * @brief Render scene view panel
     */
        void Render() override;

        /**
     * @brief Shutdown the scene view panel
     */
        void Shutdown() override;

        /**
     * @brief Handle panel events
     * @param eventType Event type
     * @param eventData Event data
     * @return true if event was handled
     */
        bool HandleEvent(const std::string& eventType, void* eventData) override;

        /**
     * @brief Set DirectX device for rendering
     * @param device DirectX device
     * @param context DirectX context
     */
        void SetDevice(ID3D11Device* device, ID3D11DeviceContext* context);

#ifdef _WIN32
        /// @brief Give the panel access to the editor's attach-mode GraphicsEngine
        /// (owned by EditorUI, non-owning here) so it can drive
        /// Spark::RenderWorldBasic() to render an ECS World into the viewport.
        void SetGraphics(GraphicsEngine* graphics) { m_graphics = graphics; }
#endif

        /// An explicit request for Game View takes precedence over the initial dock fallback.
        void CancelStartupFocus() { m_requestFocusOnNextRender = false; }

        /// @brief Inject the shared ECS World to render (owned by EditorUI; the
        /// panel holds a non-owning pointer). Unit C1: the panel no longer owns
        /// its own demo World — EditorUI owns the single live document World.
        /// Any in-flight gizmo drag references the previous World, so it is
        /// abandoned here (SwapWorld() clears the CommandHistory separately).
        void SetWorld(World* world)
        {
            m_world = world;
            m_selectionBounds = {};
            m_previousView.reset();
            // Opening/replacing a document happens while the Project Browser
            // modal still owns focus.  ImGui can consequently leave this dock
            // node with no selected tab: its background looks like a black
            // viewport, but SceneViewPanel::RenderSceneContent() never runs.
            // Request focus once on the next frame so the first opened scene
            // is visible immediately.  Once this panel has rendered an active
            // frame, later World swaps (including play-mode rollback) preserve
            // whichever viewport tab the user selected.
            if (!m_hasRenderedActiveFrame)
                m_requestFocusOnNextRender = true;
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            m_gizmoHoverAxis = -1;
            m_gizmoDragEntity = entt::null;
            m_selectedEntityId = 0;
        }

        /// @brief Wire the EditorUI document-selection sink (same Unit C2
        /// pattern as HierarchyPanel::SetSelectionSink). Supplies the selected
        /// World entity for the W9 viewport tools (translate gizmo, duplicate,
        /// align-to-ground, focus). Tools stay disabled while unwired.
        void SetSelectionSink(EditorUI* sink) { m_selectionSink = sink; }

        /// @brief Set collaborative session for peer visualization in viewport
        void SetCollabSession(CollaborativeEditSession* session) { m_collabSession = session; }

        /// @brief Select the active viewport transform tool. Cancels any in-flight drag
        /// so a mode switch mid-drag cannot commit a command for the wrong tool.
        void SetGizmoMode(GizmoMode mode)
        {
            if (m_gizmoMode == mode)
                return;
            m_gizmoMode = mode;
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            m_gizmoHoverAxis = -1;
            m_gizmoDragEntity = entt::null;
        }

        GizmoMode GetGizmoMode() const { return m_gizmoMode; }
        bool IsSnapEnabled() const { return m_snapEnabled; }
        void SetSnapEnabled(bool enabled) { m_snapEnabled = enabled; }
        void ToggleSnap() { m_snapEnabled = !m_snapEnabled; }
        /// The main and panel toolbars both edit the gizmos' live increments.
        void RenderSnapControls();

#ifdef _WIN32
        /// @brief Counts measured by the last RenderWorldBasic() / studio viewport call.
        /// SceneStatisticsPanel publishes these as the editor's render statistics; without
        /// them it can only say "Preview — not connected", because nothing else in the
        /// editor measures what the viewport actually submitted.
        const Spark::WorldBasicRenderStats& GetLastRenderStats() const { return m_lastRenderStats; }
        int GetMSAASampleCount() const { return m_msaaSamples; }
#endif

      private:
        [[nodiscard]] bool RenderToolbar();
        void RenderViewTools(bool stacked);
        bool RestoreCamera(const CameraBookmark& camera);
        std::optional<SceneSelection::Corners> SelectedCorners() const;
        void RenderCameraMenu();
        CameraBookmark CurrentCamera() const;
        void RenderSceneContent();
        void SetCameraPreset(float yawRadians, float pitchRadians);
        void RenderPeerOverlays();
        void HandleInput();
        void UpdateCamera(float deltaTime);
        void CreateRenderTexture(int width, int height);
#ifdef _WIN32
        void RenderWorldGridOverlay(float imgX, float imgY, float imgW, float imgH);
        void RenderSelectionBoundsOverlay(float imgX, float imgY, float imgW, float imgH);
        void RenderSceneEntityBadges(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
        void RenderViewportTopOverlayBar(float imgX, float imgY, float imgW, float imgH, const ViewportHud& hud);
        void RenderOrientationGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
        void RenderViewportTelemetryOverlay(float imgX, float imgY, float imgW, float imgH, const ViewportHud& hud);
        bool EnsureStudioPipelineResources();
        void RenderStudioViewportPass();
#endif

        // W9 scene-edit tools (translate gizmo / duplicate / align / focus)
        void HandleEditShortcuts();
        ::EntityID GetSelectedWorldEntity() const;
        void FocusSelectedEntity();
        void DuplicateSelectedEntity();
        void AlignSelectedEntityToGround();
#ifdef _WIN32
        void ComputeCameraMatrices(DirectX::XMMATRIX& view, DirectX::XMMATRIX& proj) const;
        /// Dispatches to the translate/rotate/scale gizmo for the active tool mode.
        void RenderTransformGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
        void RenderTranslateGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
        void RenderRotateGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
        void RenderScaleGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered);
#endif

      private:
        // Rendering resources
        ComPtr<ID3D11Device> m_device;
        ComPtr<ID3D11DeviceContext> m_context;
        ComPtr<ID3D11Texture2D> m_msaaRenderTarget;
        ComPtr<ID3D11RenderTargetView> m_msaaRtv;
        ComPtr<ID3D11Texture2D> m_renderTarget;
        ComPtr<ID3D11RenderTargetView> m_rtv;
        ComPtr<ID3D11ShaderResourceView> m_srv;
        ComPtr<ID3D11Texture2D> m_depthTexture;
        ComPtr<ID3D11DepthStencilView> m_dsv;
        int m_msaaSamples = 1;

#ifdef _WIN32
        // Dedicated D3D11 studio viewport pipeline (atmospheric sky, studio PBR + UE5-style
        // triplanar WorldGrid blockout shader, and depth-tested derivative-AA ground grid).
        bool m_studioPipelineAttempted = false;
        bool m_studioPipelineReady = false;
        ComPtr<ID3D11VertexShader> m_skyVS;
        ComPtr<ID3D11PixelShader> m_skyPS;
        ComPtr<ID3D11VertexShader> m_studioMeshVS;
        ComPtr<ID3D11PixelShader> m_studioMeshPS;
        ComPtr<ID3D11InputLayout> m_studioMeshLayout;
        ComPtr<ID3D11VertexShader> m_gridVS;
        ComPtr<ID3D11PixelShader> m_gridPS;
        ComPtr<ID3D11Buffer> m_studioFrameCB;
        ComPtr<ID3D11Buffer> m_studioObjectCB;
        ComPtr<ID3D11Buffer> m_sceneBasicFrameCB;
        ComPtr<ID3D11Buffer> m_sceneBasicObjectCB;
        ComPtr<ID3D11SamplerState> m_studioSampler;
        ComPtr<ID3D11Texture2D> m_fallbackWhiteTex;
        ComPtr<ID3D11ShaderResourceView> m_fallbackWhiteSRV;
        ComPtr<ID3D11RasterizerState> m_solidRasterState;
        ComPtr<ID3D11RasterizerState> m_wireframeRasterState;
        ComPtr<ID3D11RasterizerState> m_noCullRasterState;
        ComPtr<ID3D11DepthStencilState> m_skyDepthState;
        ComPtr<ID3D11DepthStencilState> m_opaqueDepthState;
        ComPtr<ID3D11DepthStencilState> m_readOnlyDepthState;
        ComPtr<ID3D11BlendState> m_alphaBlendState;
        ComPtr<ID3D11Buffer> m_studioSphereVB;
        ComPtr<ID3D11Buffer> m_studioSphereIB;
        UINT m_studioSphereIndexCount = 0;
#endif

#ifdef _WIN32
        // Non-owning: GraphicsEngine attached to the editor's device, owned by
        // EditorUI. Null until EditorUI::SetGraphicsDevice() has run.
        GraphicsEngine* m_graphics = nullptr;
#endif

        // Non-owning: the single live ECS World (the document being edited),
        // owned by EditorUI. Null until EditorUI::SetGraphicsDevice() has run
        // and called SetWorld(). The mesh cache stays panel-side (a rendering
        // concern) even though the World itself moved to EditorUI.
        World* m_world = nullptr;
        SceneSelection::MeshBounds m_selectionBounds;
        std::optional<CameraBookmark> m_previousView;

#ifdef _WIN32
        Spark::WorldMeshCache m_meshCache;
        Spark::WorldBasicRenderStats m_lastRenderStats;
#endif

        // Camera controls — architectural 3/4 studio perspective so 3D depth, lighting normals,
        // and ground-plane spatial scale read immediately on first open.
        static constexpr float kDefaultCameraDistance = 7.4f;
        static constexpr float kDefaultCameraYaw = -0.62f;
        static constexpr float kDefaultCameraPitch = 0.42f;
        float m_cameraDistance = kDefaultCameraDistance;
        float m_cameraYaw = kDefaultCameraYaw;
        float m_cameraPitch = kDefaultCameraPitch;
        float m_cameraSpeed = 5.0f;
        // Orbit focus point: eye = m_cameraTarget - forward(yaw,pitch) * m_cameraDistance.
        // WASD/QE (UpdateCamera) pans this point; right-drag/wheel (HandleInput)
        // orbit/zoom around it (see RenderSceneContent()).
        DirectX::XMFLOAT3 m_cameraTarget = {0.0f, 0.55f, 0.20f};

        // Scene state
        bool m_showGrid = true;
        bool m_showGizmos = true;
        bool m_requestFocusOnNextRender = true;
        bool m_hasRenderedActiveFrame = false;
        int m_renderTextureWidth = 512;
        int m_renderTextureHeight = 512;

        // Render mode
        enum class RenderMode
        {
            Shaded,
            Wireframe,
            Unlit,
            Normals,
            Depth
        };
        RenderMode m_renderMode = RenderMode::Shaded;

        // Gizmo mode (the enum is declared public — EditorUI drives it).
        GizmoMode m_gizmoMode = GizmoMode::Move;

        // Collaborative peer visualization
        CollaborativeEditSession* m_collabSession = nullptr;

        // SelectionManager integration — tracks the primary selected entity
        // so the scene view can render gizmo highlights on it.
        uint64_t m_selectedEntityId = 0;       ///< Primary selected entity (0 = none).
        uint32_t m_selectionMgrCallbackId = 0; ///< SelectionManager subscription handle.

        // ── W9 scene-edit tools ─────────────────────────────────────────────
        // Non-owning; supplies the World-mode selected entity
        // (EditorUI::GetSelectedEntity) — the document selection the
        // Hierarchy publishes and the Inspector consumes.
        EditorUI* m_selectionSink = nullptr;

        bool m_snapEnabled = false; ///< Grid snap applied to gizmo translation drags.
        float m_snapSize = 1.0f;
        GridSeries m_gridSeries = GridSeries::Binary;
        float m_angleSnap = kRotationSnapDegrees;
        CameraBookmarks m_bookmarks;

        // Translate-gizmo drag state (Move mode). Captures entity id + start
        // snapshots — never component pointers, which EnTT invalidates on
        // storage growth.
        bool m_gizmoDragging = false;
        int m_gizmoDragAxis = -1;  ///< 0=X 1=Y 2=Z while dragging, else -1.
        int m_gizmoHoverAxis = -1; ///< Axis under the mouse this frame, else -1.
        ::EntityID m_gizmoDragEntity = entt::null;
        DirectX::XMFLOAT3 m_dragStartLocalPos = {0.0f, 0.0f, 0.0f};
        DirectX::XMFLOAT3 m_dragStartWorldPos = {0.0f, 0.0f, 0.0f};
        DirectX::XMFLOAT3 m_dragStartRotation = {0.0f, 0.0f, 0.0f}; ///< Euler degrees at rotate-drag start.
        DirectX::XMFLOAT3 m_dragStartScale = {1.0f, 1.0f, 1.0f};    ///< Local scale at scale-drag start.
        float m_dragStartScreenAngle = 0.0f; ///< Mouse angle around the gizmo centre at rotate-drag start.
        float m_dragStartMouseX = 0.0f;
        float m_dragStartMouseY = 0.0f;
    };

} // namespace SparkEditor
