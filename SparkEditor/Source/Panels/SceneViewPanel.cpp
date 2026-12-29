/**
 * @file SceneViewPanel.cpp
 * @brief Implementation of the Scene View panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "SceneViewPanel.h"
#include "SelectionManager.h"
#include "../Core/EditorIcons.h"
#include "../Core/EditorFonts.h"
#include "../Core/EditorUI.h"
#include "../Core/ProjectManager.h"
#include "../Gizmos/SceneEditTools.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <d3dcompiler.h>
#include "Engine/ECS/Components/CoreComponents.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/Mesh.h"
#endif
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    SceneViewPanel::SceneViewPanel() : EditorPanel("Scene View", "scene_view_panel") {}

    SceneViewPanel::~SceneViewPanel()
    {
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
    }

    bool SceneViewPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        std::cout << "Initializing Scene View panel\n";

        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }

        // Subscribe to the editor-wide SelectionManager so the scene view
        // tracks which entity has the selection highlight / gizmo.
        m_selectionMgrCallbackId = SelectionManager::GetInstance().OnSelectionChanged(
            [this](const SelectionChangedEvent& event)
            {
                if (event.current.empty())
                    m_selectedEntityId = 0;
                else
                    m_selectedEntityId = event.current.back();
            });

        m_isInitialized = true;
        return true;
    }

    void SceneViewPanel::Update(float deltaTime)
    {
        UpdateCamera(deltaTime);
    }

    void SceneViewPanel::Render()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        if (!IsVisible())
            return;

        // The first project/world swap is initiated from a modal.  Without an
        // explicit one-shot focus request ImGui may display the dockspace
        // background while neither Scene View nor Game View is the selected
        // tab.  That surface is easily mistaken for a failed black render
        // target (and no grid/diagnostic overlays appear because BeginPanel()
        // returns false).  Selecting the tab is exactly what a manual click
        // did in the live reproduction.  m_hasRenderedActiveFrame prevents
        // subsequent scene/play-mode swaps from stealing focus.
        if (m_requestFocusOnNextRender)
            ImGui::SetNextWindowFocus();

        if (BeginPanel())
        {
            m_requestFocusOnNextRender = false;
            m_hasRenderedActiveFrame = true;
            RenderToolbar();

            // Get available space for scene rendering
            ImVec2 viewportSize = ImGui::GetContentRegionAvail();

            if (viewportSize.x > 0 && viewportSize.y > 0)
            {
                // Update render texture size if needed
                if (m_renderTextureWidth != (int)viewportSize.x || m_renderTextureHeight != (int)viewportSize.y)
                {
                    CreateRenderTexture(static_cast<int>(viewportSize.x), static_cast<int>(viewportSize.y));
                }

                RenderSceneContent();

                // Display scene texture
                if (m_srv)
                {
                    ImGui::Image(static_cast<void*>(m_srv.Get()), viewportSize);

                    const ImVec2 gridMin = ImGui::GetItemRectMin();
                    const ImVec2 gridMax = ImGui::GetItemRectMax();
                    ImDrawList* drawList = ImGui::GetWindowDrawList();

                    // Subtle top studio bezel gradient & razor-sharp 1px inner viewport frame
                    drawList->AddRectFilledMultiColor(gridMin, ImVec2(gridMax.x, gridMin.y + Spark::Ui::Px(28.0f)),
                                                      Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.34f),
                                                      Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.34f),
                                                      Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.0f),
                                                      Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.0f));
                    drawList->AddRect(gridMin, gridMax, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.9f));

#ifdef _WIN32
                    // Only use the 2D fallback overlay grid when the depth-tested D3D11 studio grid did not run.
                    const bool studioGpuGridActive = m_studioPipelineReady && m_graphics && m_world;
                    if (m_showGrid && !studioGpuGridActive)
                    {
                        RenderWorldGridOverlay(gridMin.x, gridMin.y, viewportSize.x, viewportSize.y);
                    }

                    if (!m_graphics || !m_world || m_lastRenderStats.drawn == 0)
                    {
                        std::string diagnostic;
                        if (!m_graphics)
                            diagnostic = "Viewport renderer unavailable";
                        else if (!m_world)
                            diagnostic = "No scene World attached";
                        else if (m_lastRenderStats.candidates == 0)
                            diagnostic = "No visible MeshRenderer or SpriteRenderer entities";
                        else
                            diagnostic = "Renderable candidates found, but no geometry was drawable";
                        // Status is glyph + text, never colour alone.
                        diagnostic.insert(0, std::string(Spark::Ui::StatusGlyph(Spark::Ui::Status::Warning)) + "  ");
                        const ImVec2 textSize = ImGui::CalcTextSize(diagnostic.c_str());
                        const ImVec2 pad = Spark::Ui::Px2(10.0f, 5.0f);
                        const ImVec2 textPos{gridMin.x + (viewportSize.x - textSize.x) * 0.5f,
                                             gridMin.y + Spark::Ui::Px(18.0f)};
                        drawList->AddRectFilled({textPos.x - pad.x, textPos.y - pad.y},
                                                {textPos.x + textSize.x + pad.x, textPos.y + textSize.y + pad.y},
                                                Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.90f),
                                                Spark::Ui::Px(4.0f));
                        drawList->AddRect({textPos.x - pad.x, textPos.y - pad.y},
                                          {textPos.x + textSize.x + pad.x, textPos.y + textSize.y + pad.y},
                                          Spark::Ui::Col(Spark::Ui::Role::BorderSubtle), Spark::Ui::Px(4.0f));
                        drawList->AddText(textPos, Spark::Ui::Col(Spark::Ui::Role::WarningText), diagnostic.c_str());
                    }
#endif
                }
                else
                {
                    // Fallback scene view when no render texture is available
                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                    ImVec2 pos = ImGui::GetCursorScreenPos();
                    ImVec2 maxPos(pos.x + viewportSize.x, pos.y + viewportSize.y);

                    // Sunken background with a minor/major grid in the border roles.
                    drawList->AddRectFilled(pos, maxPos, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken));
                    const ImU32 minorLine = Spark::Ui::Col(Spark::Ui::Role::BorderSubtle);
                    const ImU32 majorLine = Spark::Ui::Col(Spark::Ui::Role::BorderStrong, 0.6f);

                    // Grid configuration
                    const float gridSpacingSmall = Spark::Ui::Px(32.0f);
                    const float gridSpacingLarge = gridSpacingSmall * 4.0f;
                    float cx = pos.x + viewportSize.x * 0.5f;
                    float cy = pos.y + viewportSize.y * 0.5f;

                    // Minor grid lines
                    for (float x = fmodf(cx, gridSpacingSmall); x < viewportSize.x; x += gridSpacingSmall)
                    {
                        drawList->AddLine(ImVec2(pos.x + x, pos.y), ImVec2(pos.x + x, maxPos.y), minorLine);
                    }
                    for (float y = fmodf(cy, gridSpacingSmall); y < viewportSize.y; y += gridSpacingSmall)
                    {
                        drawList->AddLine(ImVec2(pos.x, pos.y + y), ImVec2(maxPos.x, pos.y + y), minorLine);
                    }

                    // Major grid lines
                    for (float x = fmodf(cx, gridSpacingLarge); x < viewportSize.x; x += gridSpacingLarge)
                    {
                        drawList->AddLine(ImVec2(pos.x + x, pos.y), ImVec2(pos.x + x, maxPos.y), majorLine);
                    }
                    for (float y = fmodf(cy, gridSpacingLarge); y < viewportSize.y; y += gridSpacingLarge)
                    {
                        drawList->AddLine(ImVec2(pos.x, pos.y + y), ImVec2(maxPos.x, pos.y + y), majorLine);
                    }

                    // Origin axes: the vertical line is the Y axis, the horizontal one the X axis.
                    const float axisThickness = 1.5f * Spark::Ui::Scale();
                    drawList->AddLine(ImVec2(cx, pos.y), ImVec2(cx, maxPos.y),
                                      Spark::Ui::Col(Spark::Ui::Role::AxisY, 0.5f), axisThickness);
                    drawList->AddLine(ImVec2(pos.x, cy), ImVec2(maxPos.x, cy),
                                      Spark::Ui::Col(Spark::Ui::Role::AxisX, 0.5f), axisThickness);

                    // Origin crosshair
                    drawList->AddCircle(ImVec2(cx, cy), Spark::Ui::Px(6.0f),
                                        Spark::Ui::Col(Spark::Ui::Role::TextSecondary, 0.4f), 12);

                    // "No render target" label
                    const char* label = "Scene View — No Render Target";
                    ImVec2 textSize = ImGui::CalcTextSize(label);
                    ImVec2 textPos(pos.x + (viewportSize.x - textSize.x) * 0.5f,
                                   pos.y + (viewportSize.y - textSize.y) * 0.5f);
                    const ImVec2 labelPad = Spark::Ui::Px2(8.0f, 4.0f);
                    drawList->AddRectFilled(
                        ImVec2(textPos.x - labelPad.x, textPos.y - labelPad.y),
                        ImVec2(textPos.x + textSize.x + labelPad.x, textPos.y + textSize.y + labelPad.y),
                        Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.85f), Spark::Ui::Px(3.0f));
                    drawList->AddText(textPos, Spark::Ui::Col(Spark::Ui::Role::TextSecondary), label);

                    // Use InvisibleButton so the area registers as an interactive item
                    // for hover detection and input handling
                    ImGui::SetCursorScreenPos(pos);
                    ImGui::InvisibleButton("##SceneViewArea", viewportSize);
                }

                // The last submitted item is the scene image (or the fallback
                // InvisibleButton, which covers the same rect) — capture its
                // rect and hover state for input routing and the gizmo overlay.
                const ImVec2 imagePos = ImGui::GetItemRectMin();
                const bool viewportHovered = ImGui::IsItemHovered();

                // Handle input in scene view
                if (viewportHovered)
                {
                    HandleInput();
                    HandleEditShortcuts();
                }

#ifdef _WIN32
                // W9: selection bounding wireframe + diegetic entity badges + transform gizmo + UE5 HUD pills.
                if (m_showGizmos)
                {
                    RenderSelectionBoundsOverlay(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y);
                    RenderSceneEntityBadges(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y, viewportHovered);
                    RenderTransformGizmo(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y, viewportHovered);
                }
                RenderViewportTopOverlayBar(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y);
                RenderOrientationGizmo(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y, viewportHovered);
                RenderViewportTelemetryOverlay(imagePos.x, imagePos.y, viewportSize.x, viewportSize.y);
#else
                (void)imagePos;
#endif

                // Render collaborative peer overlays on top of scene
                RenderPeerOverlays();
            }
        }
        EndPanel();
    }

    void SceneViewPanel::RenderPeerOverlays()
    {
        if (!m_collabSession || !m_collabSession->IsConnected())
            return;

        auto peers = m_collabSession->GetConnectedPeers();
        if (peers.size() <= 1)
            return;

        PeerID localId = m_collabSession->GetLocalPeerID();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImVec2 windowPos = ImGui::GetWindowPos();
        float yOffset = Spark::Ui::Px(40.0f); // Below toolbar

        for (const auto& peer : peers)
        {
            if (peer.id == localId)
                continue;

            ImU32 color = IM_COL32(static_cast<int>(peer.color.r * 255), static_cast<int>(peer.color.g * 255),
                                   static_cast<int>(peer.color.b * 255), 200);

            // Draw peer name tag with selection info in top-right corner
            std::string label = peer.userName;
            if (!peer.selectedNode.empty())
            {
                label += " [" + peer.selectedNode + "]";
            }

            ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
            const float padding = Spark::Ui::Px(4.0f);
            float tagX = windowPos.x + ImGui::GetWindowWidth() - textSize.x - padding * 3.0f;
            float tagY = windowPos.y + yOffset;

            // Background pill
            drawList->AddRectFilled(ImVec2(tagX - padding, tagY - padding),
                                    ImVec2(tagX + textSize.x + padding, tagY + textSize.y + padding),
                                    Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.85f), Spark::Ui::Px(3.0f));

            // Colored left border
            drawList->AddRectFilled(ImVec2(tagX - padding, tagY - padding),
                                    ImVec2(tagX - padding + Spark::Ui::Px(3.0f), tagY + textSize.y + padding), color,
                                    Spark::Ui::Px(2.0f));

            // Text
            drawList->AddText(ImVec2(tagX, tagY), color, label.c_str());

            yOffset += textSize.y + padding * 3.0f;
        }
    }

    void SceneViewPanel::Shutdown()
    {
        // SelectionManager is a singleton that outlives the panels (EditorUI clears
        // m_panels well before SelectionManager::Shutdown), so the callback capturing
        // `this` must be removed here or a later selection change touches freed memory.
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
#ifdef _WIN32
        SetDevice(nullptr, nullptr);
#endif
        m_world = nullptr;
        m_selectionSink = nullptr;
        m_collabSession = nullptr;
        m_gizmoDragging = false;
        m_gizmoDragAxis = -1;
        m_gizmoHoverAxis = -1;
        m_gizmoDragEntity = entt::null;
        m_selectedEntityId = 0;
        EditorPanel::Shutdown();
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Scene View panel shut down");
    }

    bool SceneViewPanel::HandleEvent(const std::string& eventType, void* eventData)
    {
        return false;
    }

    void SceneViewPanel::SetDevice(ID3D11Device* device, ID3D11DeviceContext* context)
    {
#ifdef _WIN32
        if (m_context)
        {
            ID3D11ShaderResourceView* empty[3]{};
            m_context->PSSetShaderResources(0, 3, empty);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        // Release all per-device studio pipeline and render-target COM objects before
        // adopting a new (or null) device so stale old-device resources never linger.
        m_skyVS.Reset();
        m_skyPS.Reset();
        m_studioMeshVS.Reset();
        m_studioMeshPS.Reset();
        m_studioMeshLayout.Reset();
        m_gridVS.Reset();
        m_gridPS.Reset();
        m_studioFrameCB.Reset();
        m_studioObjectCB.Reset();
        m_studioSampler.Reset();
        m_fallbackWhiteTex.Reset();
        m_fallbackWhiteSRV.Reset();
        m_solidRasterState.Reset();
        m_wireframeRasterState.Reset();
        m_noCullRasterState.Reset();
        m_skyDepthState.Reset();
        m_opaqueDepthState.Reset();
        m_readOnlyDepthState.Reset();
        m_alphaBlendState.Reset();
        m_studioSphereVB.Reset();
        m_studioSphereIB.Reset();
        m_studioSphereIndexCount = 0;

        m_msaaRenderTarget.Reset();
        m_msaaRtv.Reset();
        m_renderTarget.Reset();
        m_rtv.Reset();
        m_srv.Reset();
        m_depthTexture.Reset();
        m_dsv.Reset();
        m_msaaSamples = 1;
        const int previousWidth = std::exchange(m_renderTextureWidth, 0);
        const int previousHeight = std::exchange(m_renderTextureHeight, 0);
        std::destroy_at(&m_meshCache);
        std::construct_at(&m_meshCache);

        m_device = device;
        m_context = context;
        m_studioPipelineAttempted = false;
        m_studioPipelineReady = false;

        if (!m_device || !m_context)
        {
            return;
        }

        // Create render texture and studio shader pipeline
        CreateRenderTexture(previousWidth > 0 ? previousWidth : 512, previousHeight > 0 ? previousHeight : 512);
        EnsureStudioPipelineResources();
#else
        (void)device;
        (void)context;
#endif
    }

    void SceneViewPanel::RenderToolbar()
    {
        if (!Spark::Ui::BeginPanelToolbar("##SceneViewToolbar"))
            return;

        // Transform tool buttons with icons
        auto GizmoButton = [&](const char* id, const char* icon, GizmoMode mode, const char* tooltip)
        {
            if (Spark::Ui::IconButton(id, icon, tooltip, m_gizmoMode == mode))
            {
                // EditorUI owns the tool selection (main toolbar, W/E/R, command
                // palette); publish through it so every surface stays in sync.
                if (m_selectionSink)
                {
                    switch (mode)
                    {
                    case GizmoMode::Move:
                        m_selectionSink->SetTransformTool(EditorUI::TransformTool::Move);
                        break;
                    case GizmoMode::Rotate:
                        m_selectionSink->SetTransformTool(EditorUI::TransformTool::Rotate);
                        break;
                    case GizmoMode::Scale:
                        m_selectionSink->SetTransformTool(EditorUI::TransformTool::Scale);
                        break;
                    }
                }
                else
                {
                    SetGizmoMode(mode);
                }
            }
            ImGui::SameLine();
        };

        GizmoButton("Move", ICON_FA_ARROWS_ALT, GizmoMode::Move, "Move (W)");
        GizmoButton("Rotate", ICON_FA_SYNC_ALT, GizmoMode::Rotate, "Rotate (E)");
        GizmoButton("Scale", ICON_FA_EXPAND, GizmoMode::Scale, "Scale (R)");
        Spark::Ui::ToolbarSeparator();

        // Render mode dropdown, sized to its longest entry.
        const char* renderModeNames[] = {"Shaded", "Wireframe", "Unlit", "Normals", "Depth"};
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("Wireframe").x + ImGui::GetFrameHeight() +
                                ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::BeginCombo("##RenderMode", renderModeNames[(int)m_renderMode]))
        {
            for (int i = 0; i < 5; i++)
            {
                bool selected = ((int)m_renderMode == i);
                if (ImGui::Selectable(renderModeNames[i], selected))
                    m_renderMode = (RenderMode)i;
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Render Mode");
        Spark::Ui::ToolbarSeparator();

        // Overlay toggles
        if (Spark::Ui::IconButton("Grid", ICON_FA_GRID, "Show grid", m_showGrid))
            m_showGrid = !m_showGrid;
        ImGui::SameLine();
        if (Spark::Ui::IconButton("Gizmos", ICON_FA_CUBE, "Show gizmos", m_showGizmos))
            m_showGizmos = !m_showGizmos;
        Spark::Ui::ToolbarSeparator();

        // Grid snap toggle + size — applied to gizmo translation drags (W9).
        {
            if (Spark::Ui::IconButton("Snap", ICON_FA_MAGNET, "Grid Snap (gizmo translation)", m_snapEnabled))
                m_snapEnabled = !m_snapEnabled;
            ImGui::SameLine();

            constexpr float kSnapSizes[] = {0.25f, 0.5f, 1.0f, 2.0f};
            const char* kSnapLabels[] = {"0.25", "0.5", "1", "2"};
            int snapIndex = 2;
            for (int i = 0; i < 4; i++)
            {
                if (m_snapSize == kSnapSizes[i])
                    snapIndex = i;
            }
            ImGui::SetNextItemWidth(Spark::Ui::Em(3.5f));
            if (ImGui::BeginCombo("##SnapSize", kSnapLabels[snapIndex]))
            {
                for (int i = 0; i < 4; i++)
                {
                    const bool selected = (i == snapIndex);
                    if (ImGui::Selectable(kSnapLabels[i], selected))
                        m_snapSize = kSnapSizes[i];
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Snap Size (m)");
        }
        Spark::Ui::ToolbarSeparator();

        // Scene-edit actions on the current World selection (W9).
        {
            const bool hasSelection = GetSelectedWorldEntity() != entt::null;
            if (Spark::Ui::IconButton("FocusSel", ICON_FA_CROSSHAIRS, "Frame Selection (F)", false, hasSelection))
                FocusSelectedEntity();
            ImGui::SameLine();
            if (Spark::Ui::IconButton("Duplicate", ICON_FA_COPY, "Duplicate (Ctrl+D)", false, hasSelection))
                DuplicateSelectedEntity();
            ImGui::SameLine();
            if (Spark::Ui::IconButton("AlignGround", ICON_FA_ARROW_DOWN, "Align to Ground (End)", false, hasSelection))
                AlignSelectedEntityToGround();
        }
        Spark::Ui::ToolbarSeparator();

        // Quick camera viewpoint presets
        if (ImGui::SmallButton("3/4"))
            SetCameraPreset(kDefaultCameraYaw, kDefaultCameraPitch);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Reset to studio 3/4 perspective view");
        ImGui::SameLine();
        if (ImGui::SmallButton("Top"))
            SetCameraPreset(0.0f, 1.48f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Top-down plan view (+Y)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Front"))
            SetCameraPreset(0.0f, 0.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Front elevation view (+Z)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Right"))
            SetCameraPreset(-1.5707963f, 0.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Right elevation view (+X)");
        Spark::Ui::ToolbarSeparator();

        // Camera speed
        ImGui::SetNextItemWidth(Spark::Ui::Em(5.5f));
        ImGui::DragFloat("##CamSpeed", &m_cameraSpeed, 0.1f, 0.1f, 50.0f, ICON_FA_CAMERA " %.1f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Camera Speed (RMB + WASD/QE)");

        Spark::Ui::EndPanelToolbar();
    }

    void SceneViewPanel::SetCameraPreset(float yawRadians, float pitchRadians)
    {
        m_cameraYaw = yawRadians;
        m_cameraPitch = std::clamp(pitchRadians, -1.5f, 1.5f);
    }

#ifdef _WIN32
    namespace
    {
        // D3D11 Get calls return owned references, including each non-null array entry.
        template <typename T, size_t N> struct SavedBindings
        {
            T* slots[N]{};

            ~SavedBindings()
            {
                for (auto* slot : slots)
                {
                    if (slot)
                        slot->Release();
                }
            }
        };

        struct ScopedViewportState
        {
            ID3D11DeviceContext* context;
            SavedBindings<ID3D11RenderTargetView, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets;
            ComPtr<ID3D11DepthStencilView> depth;
            UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
            ComPtr<ID3D11RasterizerState> rasterizer;
            ComPtr<ID3D11BlendState> blend;
            FLOAT blendFactor[4]{};
            UINT sampleMask = 0;
            ComPtr<ID3D11DepthStencilState> stencil;
            UINT stencilRef = 0;
            ComPtr<ID3D11VertexShader> vs;
            ComPtr<ID3D11PixelShader> ps;
            SavedBindings<ID3D11ClassInstance, D3D11_SHADER_MAX_INTERFACES> vsClasses, psClasses;
            UINT vsCount = D3D11_SHADER_MAX_INTERFACES;
            UINT psCount = D3D11_SHADER_MAX_INTERFACES;
            SavedBindings<ID3D11Buffer, 2> vsBuffers, psBuffers;
            SavedBindings<ID3D11ShaderResourceView, 3> resources;
            ComPtr<ID3D11SamplerState> sampler;
            ComPtr<ID3D11InputLayout> layout;
            ComPtr<ID3D11Buffer> vertices, indices;
            UINT stride = 0, vertexOffset = 0, indexOffset = 0;
            DXGI_FORMAT format{};
            D3D11_PRIMITIVE_TOPOLOGY topology{};

            ScopedViewportState(const ScopedViewportState&) = delete;
            ScopedViewportState& operator=(const ScopedViewportState&) = delete;

            explicit ScopedViewportState(ID3D11DeviceContext* ctx) : context(ctx)
            {
                context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets.slots,
                                            depth.GetAddressOf());
                context->RSGetViewports(&viewportCount, viewports);
                context->RSGetState(rasterizer.GetAddressOf());
                context->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
                context->OMGetDepthStencilState(stencil.GetAddressOf(), &stencilRef);
                context->VSGetShader(vs.GetAddressOf(), vsClasses.slots, &vsCount);
                context->PSGetShader(ps.GetAddressOf(), psClasses.slots, &psCount);
                context->VSGetConstantBuffers(0, 2, vsBuffers.slots);
                context->PSGetConstantBuffers(0, 2, psBuffers.slots);
                context->PSGetShaderResources(0, 3, resources.slots);
                context->PSGetSamplers(0, 1, sampler.GetAddressOf());
                context->IAGetInputLayout(layout.GetAddressOf());
                context->IAGetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &vertexOffset);
                context->IAGetIndexBuffer(indices.GetAddressOf(), &format, &indexOffset);
                context->IAGetPrimitiveTopology(&topology);
                ID3D11ShaderResourceView* empty[3]{};
                context->PSSetShaderResources(0, 3, empty);
            }

            ~ScopedViewportState()
            {
                ID3D11ShaderResourceView* empty[3]{};
                context->PSSetShaderResources(0, 3, empty);
                context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets.slots, depth.Get());
                context->RSSetViewports(viewportCount, viewports);
                context->RSSetState(rasterizer.Get());
                context->OMSetBlendState(blend.Get(), blendFactor, sampleMask);
                context->OMSetDepthStencilState(stencil.Get(), stencilRef);
                context->VSSetShader(vs.Get(), vsClasses.slots, vsCount);
                context->PSSetShader(ps.Get(), psClasses.slots, psCount);
                context->VSSetConstantBuffers(0, 2, vsBuffers.slots);
                context->PSSetConstantBuffers(0, 2, psBuffers.slots);
                context->PSSetShaderResources(0, 3, resources.slots);
                context->PSSetSamplers(0, 1, sampler.GetAddressOf());
                context->IASetInputLayout(layout.Get());
                context->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &vertexOffset);
                context->IASetIndexBuffer(indices.Get(), format, indexOffset);
                context->IASetPrimitiveTopology(topology);
            }
        };
    } // namespace
#endif

    void SceneViewPanel::RenderSceneContent()
    {
#ifdef _WIN32
        if (!m_device || !m_context)
            return;

        ID3D11RenderTargetView* activeRtv = (m_msaaSamples > 1 && m_msaaRtv) ? m_msaaRtv.Get() : m_rtv.Get();
        if (activeRtv)
        {
            ScopedViewportState restore(m_context.Get());
            ID3D11RenderTargetView* targets[] = {activeRtv};
            m_context->OMSetRenderTargets(1, targets, m_dsv.Get());

            const Spark::Ui::Tokens& activeTokens = Spark::Ui::ActiveTokens();
            const bool isLight = activeTokens.appearance == Spark::Ui::Appearance::Light;
            const float studioClear[4] = {
                isLight ? 0.24f : 0.075f,
                isLight ? 0.31f : 0.095f,
                isLight ? 0.42f : 0.135f,
                1.0f,
            };
            m_context->ClearRenderTargetView(activeRtv, studioClear);
            if (m_dsv)
                m_context->ClearDepthStencilView(m_dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

            D3D11_VIEWPORT viewport = {};
            viewport.Width = static_cast<float>(m_renderTextureWidth);
            viewport.Height = static_cast<float>(m_renderTextureHeight);
            viewport.MinDepth = 0.0f;
            viewport.MaxDepth = 1.0f;
            m_context->RSSetViewports(1, &viewport);

            if (m_graphics && m_world && m_renderTextureHeight > 0)
            {
                if (EnsureStudioPipelineResources())
                {
                    RenderStudioViewportPass();
                }
                else
                {
                    using namespace DirectX;
                    XMMATRIX view;
                    XMMATRIX proj;
                    ComputeCameraMatrices(view, proj);
                    const std::string projectRoot = ProjectManager::GetActiveProjectPath();
                    m_lastRenderStats =
                        Spark::RenderWorldBasic(*m_world, *m_graphics, m_meshCache, view, proj, projectRoot);
                }
            }

            if (m_msaaSamples > 1 && m_msaaRenderTarget && m_renderTarget)
            {
                m_context->ResolveSubresource(m_renderTarget.Get(), 0, m_msaaRenderTarget.Get(), 0,
                                              DXGI_FORMAT_R8G8B8A8_UNORM);
            }
        }
#endif
    }

    void SceneViewPanel::CreateRenderTexture(int width, int height)
    {
#ifdef _WIN32
        if (!m_device || width <= 0 || height <= 0)
            return;

        const auto releaseTargets = [this]()
        {
            m_msaaRenderTarget.Reset();
            m_msaaRtv.Reset();
            m_renderTarget.Reset();
            m_rtv.Reset();
            m_srv.Reset();
            m_depthTexture.Reset();
            m_dsv.Reset();
            m_msaaSamples = 1;
            m_renderTextureWidth = 0;
            m_renderTextureHeight = 0;
        };

        // Release existing resources
        releaseTargets();

        UINT colorQuality = 0;
        UINT depthQuality = 0;
        const bool canUse4xMsaa =
            SUCCEEDED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &colorQuality)) &&
            SUCCEEDED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 4, &depthQuality)) &&
            colorQuality > 0 && depthQuality > 0;

        // Resolved 1x shader-resource texture displayed by ImGui::Image
        D3D11_TEXTURE2D_DESC textureDesc = {};
        textureDesc.Width = static_cast<UINT>(width);
        textureDesc.Height = static_cast<UINT>(height);
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        textureDesc.SampleDesc.Count = 1;
        textureDesc.SampleDesc.Quality = 0;
        textureDesc.Usage = D3D11_USAGE_DEFAULT;
        textureDesc.BindFlags =
            canUse4xMsaa ? D3D11_BIND_SHADER_RESOURCE : (D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);

        HRESULT hr = m_device->CreateTexture2D(&textureDesc, nullptr, &m_renderTarget);
        if (FAILED(hr))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SceneViewPanel: CreateTexture2D failed (HR=0x%08X)",
                            static_cast<unsigned>(hr));
            releaseTargets();
            return;
        }

        hr = m_device->CreateShaderResourceView(m_renderTarget.Get(), nullptr, &m_srv);
        if (FAILED(hr))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SceneViewPanel: CreateShaderResourceView failed (HR=0x%08X)",
                            static_cast<unsigned>(hr));
            releaseTargets();
            return;
        }

        if (canUse4xMsaa)
        {
            D3D11_TEXTURE2D_DESC msaaDesc = textureDesc;
            msaaDesc.SampleDesc.Count = 4;
            msaaDesc.SampleDesc.Quality = 0;
            msaaDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (SUCCEEDED(m_device->CreateTexture2D(&msaaDesc, nullptr, &m_msaaRenderTarget)) &&
                SUCCEEDED(m_device->CreateRenderTargetView(m_msaaRenderTarget.Get(), nullptr, &m_msaaRtv)))
            {
                m_msaaSamples = 4;
            }
            else
            {
                // Clean up partial 4x MSAA allocations before falling back to 1x RTV.
                m_msaaRtv.Reset();
                m_msaaRenderTarget.Reset();
            }
        }

        if (m_msaaSamples == 1)
        {
            if (canUse4xMsaa)
            {
                // Recreate 1x target with RTV bind flag if 4x allocation failed unexpectedly.
                m_srv.Reset();
                m_renderTarget.Reset();
                textureDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(m_device->CreateTexture2D(&textureDesc, nullptr, &m_renderTarget)) ||
                    FAILED(m_device->CreateShaderResourceView(m_renderTarget.Get(), nullptr, &m_srv)))
                {
                    releaseTargets();
                    return;
                }
            }
            hr = m_device->CreateRenderTargetView(m_renderTarget.Get(), nullptr, &m_rtv);
            if (FAILED(hr))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                "SceneViewPanel: CreateRenderTargetView failed (HR=0x%08X)", static_cast<unsigned>(hr));
                releaseTargets();
                return;
            }
        }

        // Matching depth buffer (4x MSAA when color RT is 4x MSAA)
        D3D11_TEXTURE2D_DESC depthDesc = {};
        depthDesc.Width = static_cast<UINT>(width);
        depthDesc.Height = static_cast<UINT>(height);
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = 1;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = static_cast<UINT>(m_msaaSamples);
        depthDesc.SampleDesc.Quality = 0;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        hr = m_device->CreateTexture2D(&depthDesc, nullptr, &m_depthTexture);
        if (FAILED(hr))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SceneViewPanel: CreateTexture2D (depth) failed (HR=0x%08X)",
                            static_cast<unsigned>(hr));
            releaseTargets();
            return;
        }

        hr = m_device->CreateDepthStencilView(m_depthTexture.Get(), nullptr, &m_dsv);
        if (FAILED(hr))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SceneViewPanel: CreateDepthStencilView failed (HR=0x%08X)",
                            static_cast<unsigned>(hr));
            releaseTargets();
            return;
        }

        m_renderTextureWidth = width;
        m_renderTextureHeight = height;

        std::cout << "Created render texture: " << width << "x" << height << " (" << m_msaaSamples << "x MSAA)\n";
#else
        (void)width;
        (void)height;
#endif
    }

    void SceneViewPanel::HandleInput()
    {
        ImGuiIO& io = ImGui::GetIO();

        // Camera controls
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            ImVec2 delta = io.MouseDelta;
            m_cameraYaw += delta.x * 0.01f;
            m_cameraPitch += delta.y * 0.01f;

            // Clamp pitch
            if (m_cameraPitch > 1.5f)
                m_cameraPitch = 1.5f;
            if (m_cameraPitch < -1.5f)
                m_cameraPitch = -1.5f;
        }

        // Zoom with mouse wheel
        if (io.MouseWheel != 0.0f)
        {
            m_cameraDistance -= io.MouseWheel * 0.5f;
            if (m_cameraDistance < 1.0f)
                m_cameraDistance = 1.0f;
            if (m_cameraDistance > 50.0f)
                m_cameraDistance = 50.0f;
        }
    }

    void SceneViewPanel::UpdateCamera(float deltaTime)
    {
        // Only process WASD movement when the right mouse button is held inside the scene view
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
        {
            return;
        }

        ImGuiIO& io = ImGui::GetIO();

        // Compute forward and right vectors from yaw/pitch
        float cosP = cosf(m_cameraPitch);
        float forwardX = cosP * sinf(m_cameraYaw);
        float forwardY = -sinf(m_cameraPitch);
        float forwardZ = cosP * cosf(m_cameraYaw);

        float rightX = cosf(m_cameraYaw);
        float rightY = 0.0f;
        float rightZ = -sinf(m_cameraYaw);

        float moveSpeed = m_cameraSpeed * deltaTime;

        // Shift to boost speed
        if (io.KeyShift)
        {
            moveSpeed *= 2.0f;
        }

        float dx = 0.0f, dy = 0.0f, dz = 0.0f;

        // W / S -- forward / backward
        if (ImGui::IsKeyDown(ImGuiKey_W))
        {
            dx += forwardX * moveSpeed;
            dy += forwardY * moveSpeed;
            dz += forwardZ * moveSpeed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_S))
        {
            dx -= forwardX * moveSpeed;
            dy -= forwardY * moveSpeed;
            dz -= forwardZ * moveSpeed;
        }

        // A / D -- strafe left / right
        if (ImGui::IsKeyDown(ImGuiKey_A))
        {
            dx -= rightX * moveSpeed;
            dy -= rightY * moveSpeed;
            dz -= rightZ * moveSpeed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_D))
        {
            dx += rightX * moveSpeed;
            dy += rightY * moveSpeed;
            dz += rightZ * moveSpeed;
        }

        // Q / E -- down / up
        if (ImGui::IsKeyDown(ImGuiKey_Q))
        {
            dy -= moveSpeed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_E))
        {
            dy += moveSpeed;
        }

        // Pan the orbit focus point along the already-computed forward/right/up
        // vectors, so WASD/QE actually fly the camera through the scene instead
        // of collapsing into a single-axis zoom on m_cameraDistance.
        m_cameraTarget.x += dx;
        m_cameraTarget.y += dy;
        m_cameraTarget.z += dz;
    }

    // ========================================================================
    // W9 scene-edit tools
    // ========================================================================

    ::EntityID SceneViewPanel::GetSelectedWorldEntity() const
    {
        if (!m_world || !m_selectionSink)
        {
            return entt::null;
        }
        const ::EntityID selected = m_selectionSink->GetSelectedEntity();
        if (selected == entt::null || !m_world->GetRegistry().valid(selected))
        {
            return entt::null;
        }
        return selected;
    }

    void SceneViewPanel::HandleEditShortcuts()
    {
        ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput)
        {
            return;
        }

        // F — frame the selected entity in the viewport camera. Plain F only:
        // Ctrl+F belongs to the editor-wide search shortcut.
        if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false))
        {
            FocusSelectedEntity();
        }

        // Ctrl+D — duplicate the selection.
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
        {
            DuplicateSelectedEntity();
        }

        // End — align the selection to the surface below (Unreal convention).
        if (ImGui::IsKeyPressed(ImGuiKey_End, false))
        {
            AlignSelectedEntityToGround();
        }
    }

    void SceneViewPanel::FocusSelectedEntity()
    {
        const ::EntityID selected = GetSelectedWorldEntity();
        if (selected == entt::null)
        {
            return;
        }
        entt::registry& registry = m_world->GetRegistry();
        const ::Transform* transform = registry.try_get<::Transform>(selected);
        if (!transform)
        {
            return;
        }

        using namespace DirectX;
        const XMVECTOR worldPos = XMVector3TransformCoord(XMVectorZero(), transform->GetWorldMatrix(registry));
        XMStoreFloat3(&m_cameraTarget, worldPos);

        // Frame the unit-cube proxy: ~3x the largest scale axis, clamped to
        // the zoom range HandleInput() enforces. Camera state is not a
        // document mutation, so focusing is intentionally NOT routed through
        // CommandHistory (it would dirty the scene and pollute the undo
        // stack).
        const float maxScale =
            std::max({std::abs(transform->scale.x), std::abs(transform->scale.y), std::abs(transform->scale.z)});
        m_cameraDistance = std::clamp(maxScale * 3.0f, 2.0f, 50.0f);
    }

    void SceneViewPanel::DuplicateSelectedEntity()
    {
        const ::EntityID selected = GetSelectedWorldEntity();
        if (selected == entt::null)
        {
            return;
        }
        const ::EntityID copy = SceneEditTools::DuplicateEntity(*m_world, selected);
        if (copy != entt::null && m_selectionSink)
        {
            m_selectionSink->SetSelectedEntity(copy);
        }
    }

    void SceneViewPanel::AlignSelectedEntityToGround()
    {
        const ::EntityID selected = GetSelectedWorldEntity();
        if (selected == entt::null)
        {
            return;
        }
        SceneEditTools::AlignEntityToGround(*m_world, selected);
    }

#ifdef _WIN32
    void SceneViewPanel::ComputeCameraMatrices(DirectX::XMMATRIX& view, DirectX::XMMATRIX& proj) const
    {
        using namespace DirectX;

        // Spherical orbit camera: derive the eye from the same yaw/pitch
        // forward-vector formula UpdateCamera() uses, so right-drag orbit
        // (HandleInput), wheel zoom (HandleInput), and WASD/QE pan
        // (UpdateCamera) all visibly move this view.
        const float cosP = cosf(m_cameraPitch);
        const float forwardX = cosP * sinf(m_cameraYaw);
        const float forwardY = -sinf(m_cameraPitch);
        const float forwardZ = cosP * cosf(m_cameraYaw);

        const XMVECTOR at = XMVectorSet(m_cameraTarget.x, m_cameraTarget.y, m_cameraTarget.z, 1.0f);
        const XMVECTOR eye =
            XMVectorSet(m_cameraTarget.x - forwardX * m_cameraDistance, m_cameraTarget.y - forwardY * m_cameraDistance,
                        m_cameraTarget.z - forwardZ * m_cameraDistance, 1.0f);
        const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        view = XMMatrixLookAtLH(eye, at, up);

        const float aspect = (m_renderTextureHeight > 0)
                                 ? static_cast<float>(m_renderTextureWidth) / static_cast<float>(m_renderTextureHeight)
                                 : 1.0f;
        proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), aspect, 0.1f, 6000.0f);
    }

    namespace
    {
        float PointToSegmentDistance(const ImVec2& point, const ImVec2& a, const ImVec2& b)
        {
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float lenSq = dx * dx + dy * dy;
            if (lenSq < 1e-6f)
            {
                const float ex = point.x - a.x;
                const float ey = point.y - a.y;
                return std::sqrt(ex * ex + ey * ey);
            }
            const float t = std::clamp(((point.x - a.x) * dx + (point.y - a.y) * dy) / lenSq, 0.0f, 1.0f);
            const float ex = point.x - (a.x + t * dx);
            const float ey = point.y - (a.y + t * dy);
            return std::sqrt(ex * ex + ey * ey);
        }

        /// Screen-space frame shared by the three transform gizmos.
        struct GizmoScreenBasis
        {
            ImVec2 center{};
            DirectX::XMFLOAT3 worldPosition{};
            DirectX::XMFLOAT3 cameraPosition{};
            float pixelsPerMeter = 0.0f;
            std::function<bool(const DirectX::XMFLOAT3&, ImVec2&)> Project;
        };

        /// Project the entity's world origin and measure the on-screen size of one metre.
        /// Returns false when the entity is behind the camera (nothing sensible to draw).
        bool ComputeGizmoScreenBasis(const entt::registry& registry, const ::Transform& transform,
                                     const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& proj, float imgX,
                                     float imgY, float imgW, float imgH, GizmoScreenBasis& basis)
        {
            using namespace DirectX;

            XMStoreFloat3(&basis.worldPosition,
                          XMVector3TransformCoord(XMVectorZero(), transform.GetWorldMatrix(registry)));

            const XMMATRIX invView = XMMatrixInverse(nullptr, view);
            XMStoreFloat3(&basis.cameraPosition, invView.r[3]);

            basis.Project = [imgX, imgY, imgW, imgH, proj, view](const XMFLOAT3& point, ImVec2& out) -> bool
            {
                const XMVECTOR projected = XMVector3Project(XMLoadFloat3(&point), imgX, imgY, imgW, imgH, 0.0f, 1.0f,
                                                            proj, view, XMMatrixIdentity());
                XMFLOAT3 stored;
                XMStoreFloat3(&stored, projected);
                out = ImVec2(stored.x, stored.y);
                return stored.z > 0.0f && stored.z < 1.0f;
            };

            if (!basis.Project(basis.worldPosition, basis.center))
            {
                return false;
            }

            // Pixels spanned by one world metre along the camera-right axis, so the
            // rotation rings keep a stable on-screen radius at any camera distance.
            XMFLOAT3 cameraRight;
            XMStoreFloat3(&cameraRight, XMVector3Normalize(invView.r[0]));
            const XMFLOAT3 rightTip = {basis.worldPosition.x + cameraRight.x, basis.worldPosition.y + cameraRight.y,
                                       basis.worldPosition.z + cameraRight.z};
            ImVec2 rightScreen;
            basis.Project(rightTip, rightScreen);
            const float dx = rightScreen.x - basis.center.x;
            const float dy = rightScreen.y - basis.center.y;
            basis.pixelsPerMeter = std::sqrt(dx * dx + dy * dy);
            return basis.pixelsPerMeter > 1e-3f;
        }
    } // namespace

    void SceneViewPanel::RenderTransformGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        if (imgW <= 0.0f || imgH <= 0.0f)
        {
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            return;
        }

        switch (m_gizmoMode)
        {
        case GizmoMode::Move:
            RenderTranslateGizmo(imgX, imgY, imgW, imgH, viewportHovered);
            break;
        case GizmoMode::Rotate:
            RenderRotateGizmo(imgX, imgY, imgW, imgH, viewportHovered);
            break;
        case GizmoMode::Scale:
            RenderScaleGizmo(imgX, imgY, imgW, imgH, viewportHovered);
            break;
        }
    }

    void SceneViewPanel::RenderTranslateGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        using namespace DirectX;

        const ::EntityID selected = GetSelectedWorldEntity();
        if (m_gizmoDragging && selected != m_gizmoDragEntity)
        {
            // Selection changed mid-drag (e.g. hierarchy click) — abandon the
            // drag without committing a command.
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
        }
        if (selected == entt::null)
        {
            return;
        }

        entt::registry& registry = m_world->GetRegistry();
        ::Transform* transform = registry.try_get<::Transform>(selected);
        if (!transform)
        {
            return;
        }

        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);

        const XMVECTOR worldPosV = XMVector3TransformCoord(XMVectorZero(), transform->GetWorldMatrix(registry));
        XMFLOAT3 worldPos;
        XMStoreFloat3(&worldPos, worldPosV);

        auto project = [&](const XMFLOAT3& p, ImVec2& out) -> bool
        {
            const XMVECTOR s =
                XMVector3Project(XMLoadFloat3(&p), imgX, imgY, imgW, imgH, 0.0f, 1.0f, proj, view, XMMatrixIdentity());
            XMFLOAT3 sp;
            XMStoreFloat3(&sp, s);
            out = ImVec2(sp.x, sp.y);
            return sp.z > 0.0f && sp.z < 1.0f;
        };

        ImVec2 center;
        if (!project(worldPos, center))
        {
            return; // behind the camera — nothing sensible to draw
        }

        const float kAxisPixels = Spark::Ui::Px(70.0f); // on-screen axis length
        const float kArrowPixels = Spark::Ui::Px(9.0f); // arrowhead size
        const float kHitPixels = Spark::Ui::Px(8.0f);   // hover pick threshold
        const XMFLOAT3 kAxisDirs[3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
        const ImU32 kAxisColors[3] = {Spark::Ui::Col(Spark::Ui::Role::AxisX), Spark::Ui::Col(Spark::Ui::Role::AxisY),
                                      Spark::Ui::Col(Spark::Ui::Role::AxisZ)};

        ImVec2 ends[3];
        ImVec2 screenDirs[3];
        float worldPerPixel[3] = {0.0f, 0.0f, 0.0f};
        int hover = -1;
        float bestDist = kHitPixels;
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        for (int i = 0; i < 3; i++)
        {
            const XMFLOAT3 tip = {worldPos.x + kAxisDirs[i].x, worldPos.y + kAxisDirs[i].y,
                                  worldPos.z + kAxisDirs[i].z};
            ImVec2 tipScreen;
            project(tip, tipScreen);
            const float dx = tipScreen.x - center.x;
            const float dy = tipScreen.y - center.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-3f)
            {
                // Axis points straight at the camera — not draggable this frame.
                ends[i] = center;
                screenDirs[i] = ImVec2(0.0f, 0.0f);
                continue;
            }
            screenDirs[i] = ImVec2(dx / len, dy / len);
            worldPerPixel[i] = 1.0f / len; // the 1m tip offset spans 'len' pixels
            ends[i] = ImVec2(center.x + screenDirs[i].x * kAxisPixels, center.y + screenDirs[i].y * kAxisPixels);

            const float dist = PointToSegmentDistance(mouse, center, ends[i]);
            if (dist < bestDist)
            {
                bestDist = dist;
                hover = i;
            }
        }

        if (!m_gizmoDragging)
        {
            m_gizmoHoverAxis = viewportHovered ? hover : -1;
        }

        // Draw the axes into the window draw list (clipped to the panel) with dark contrast casing
        // and Unreal/Unity dual-axis planar translation quads near the pivot.
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float uiScale = Spark::Ui::Scale();
        const ImU32 casingCol = Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.86f);
        const Spark::Ui::Role axisRoles[3] = {Spark::Ui::Role::AxisX, Spark::Ui::Role::AxisY, Spark::Ui::Role::AxisZ};

        // Planar XY / XZ / YZ dual-axis squares (22%..38% along each visible axis pair)
        constexpr int kPlanePairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const Spark::Ui::Role kPlaneRoles[3] = {Spark::Ui::Role::AxisZ, Spark::Ui::Role::AxisY, Spark::Ui::Role::AxisX};
        for (int p = 0; p < 3; ++p)
        {
            const int a0 = kPlanePairs[p][0];
            const int a1 = kPlanePairs[p][1];
            if ((screenDirs[a0].x == 0.0f && screenDirs[a0].y == 0.0f) ||
                (screenDirs[a1].x == 0.0f && screenDirs[a1].y == 0.0f))
            {
                continue;
            }
            const float crossArea = std::abs(screenDirs[a0].x * screenDirs[a1].y - screenDirs[a0].y * screenDirs[a1].x);
            if (crossArea < 0.18f)
            {
                continue; // Plane viewed nearly edge-on
            }
            const float pNear = kAxisPixels * 0.20f;
            const float pFar = kAxisPixels * 0.37f;
            const ImVec2 q0(center.x + screenDirs[a0].x * pNear + screenDirs[a1].x * pNear,
                            center.y + screenDirs[a0].y * pNear + screenDirs[a1].y * pNear);
            const ImVec2 q1(center.x + screenDirs[a0].x * pFar + screenDirs[a1].x * pNear,
                            center.y + screenDirs[a0].y * pFar + screenDirs[a1].y * pNear);
            const ImVec2 q2(center.x + screenDirs[a0].x * pFar + screenDirs[a1].x * pFar,
                            center.y + screenDirs[a0].y * pFar + screenDirs[a1].y * pFar);
            const ImVec2 q3(center.x + screenDirs[a0].x * pNear + screenDirs[a1].x * pFar,
                            center.y + screenDirs[a0].y * pNear + screenDirs[a1].y * pFar);
            drawList->AddQuadFilled(q0, q1, q2, q3, Spark::Ui::Col(kPlaneRoles[p], 0.28f));
            drawList->AddQuad(q0, q1, q2, q3, Spark::Ui::Col(kPlaneRoles[p], 0.78f), 1.2f * uiScale);
        }

        for (int i = 0; i < 3; i++)
        {
            if (screenDirs[i].x == 0.0f && screenDirs[i].y == 0.0f)
            {
                continue;
            }
            const bool active = m_gizmoDragging && m_gizmoDragAxis == i;
            const bool hovered = !m_gizmoDragging && m_gizmoHoverAxis == i;
            const ImU32 color = active ? Spark::Ui::Col(Spark::Ui::Role::WarningText)
                                       : (hovered ? Spark::Ui::Col(Spark::Ui::Role::TextPrimary) : kAxisColors[i]);
            const float nx = screenDirs[i].x;
            const float ny = screenDirs[i].y;
            const ImVec2 shaftEnd(ends[i].x - nx * kArrowPixels * 0.75f, ends[i].y - ny * kArrowPixels * 0.75f);
            drawList->AddLine(center, shaftEnd, casingCol, 4.4f * uiScale);
            drawList->AddLine(center, shaftEnd, color, 2.5f * uiScale);

            const ImVec2 arrowA(ends[i].x - nx * kArrowPixels * 1.15f + ny * kArrowPixels * 0.52f,
                                ends[i].y - ny * kArrowPixels * 1.15f - nx * kArrowPixels * 0.52f);
            const ImVec2 arrowB(ends[i].x - nx * kArrowPixels * 1.15f - ny * kArrowPixels * 0.52f,
                                ends[i].y - ny * kArrowPixels * 1.15f + nx * kArrowPixels * 0.52f);
            drawList->AddTriangle(ends[i], arrowA, arrowB, casingCol, 2.0f * uiScale);
            drawList->AddTriangleFilled(ends[i], arrowA, arrowB, color);
            (void)axisRoles;
        }
        drawList->AddCircleFilled(center, 4.8f * uiScale, casingCol, 16);
        drawList->AddCircleFilled(center, 3.4f * uiScale, Spark::Ui::Col(Spark::Ui::Role::TextPrimary, 0.95f), 16);

        // Begin drag on left-press over a hovered axis.
        if (!m_gizmoDragging && viewportHovered && m_gizmoHoverAxis >= 0 &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_gizmoDragging = true;
            m_gizmoDragAxis = m_gizmoHoverAxis;
            m_gizmoDragEntity = selected;
            m_dragStartLocalPos = transform->position;
            m_dragStartWorldPos = worldPos;
            m_dragStartMouseX = mouse.x;
            m_dragStartMouseY = mouse.y;
        }

        if (!m_gizmoDragging)
        {
            return;
        }

        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const int axis = m_gizmoDragAxis;
            if (axis >= 0 && axis < 3 && worldPerPixel[axis] > 0.0f)
            {
                // Total mouse delta since drag start, projected onto the
                // axis' current screen direction → world units along the
                // (world-aligned) axis.
                const float mouseDx = mouse.x - m_dragStartMouseX;
                const float mouseDy = mouse.y - m_dragStartMouseY;
                const float alongPixels = mouseDx * screenDirs[axis].x + mouseDy * screenDirs[axis].y;
                const float worldDelta = alongPixels * worldPerPixel[axis];

                XMFLOAT3 targetWorld = m_dragStartWorldPos;
                float* coord = (&targetWorld.x) + axis;
                *coord += worldDelta;

                // Grid snap: quantise the ABSOLUTE coordinate along the
                // dragged axis so entities land on the grid rather than at
                // grid-sized offsets from where they started.
                if (m_snapEnabled && m_snapSize > 0.0f)
                {
                    *coord = std::round(*coord / m_snapSize) * m_snapSize;
                }

                const XMFLOAT3 worldDeltaVec = {targetWorld.x - m_dragStartWorldPos.x,
                                                targetWorld.y - m_dragStartWorldPos.y,
                                                targetWorld.z - m_dragStartWorldPos.z};
                const XMFLOAT3 localDelta =
                    SceneEditTools::WorldDeltaToParentLocal(registry, *transform, worldDeltaVec);

                // Live preview mutation; the single undo step is committed on
                // release from the snapshot captured at drag start.
                transform->position = {m_dragStartLocalPos.x + localDelta.x, m_dragStartLocalPos.y + localDelta.y,
                                       m_dragStartLocalPos.z + localDelta.z};
            }
        }
        else
        {
            // Release — commit the whole drag as one undoable command,
            // capturing the entity id (never a component pointer).
            // No-op drags record nothing.
            SceneEditTools::CommitEntityPosition(*m_world, m_gizmoDragEntity, m_dragStartLocalPos, transform->position);
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            m_gizmoDragEntity = entt::null;
        }
    }

    void SceneViewPanel::RenderRotateGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        using namespace DirectX;

        const ::EntityID selected = GetSelectedWorldEntity();
        if (m_gizmoDragging && selected != m_gizmoDragEntity)
        {
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
        }
        if (selected == entt::null)
        {
            return;
        }

        entt::registry& registry = m_world->GetRegistry();
        ::Transform* transform = registry.try_get<::Transform>(selected);
        if (!transform)
        {
            return;
        }

        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);

        GizmoScreenBasis basis;
        if (!ComputeGizmoScreenBasis(registry, *transform, view, proj, imgX, imgY, imgW, imgH, basis))
        {
            return;
        }

        // Exact rotation axes of the stored Euler triple. Transform::GetLocalMatrix
        // composes Rz(roll) * Rx(pitch) * Ry(yaw), so in parent space the yaw axis is
        // world Y, the pitch axis is X rotated by yaw, and the roll axis is Z rotated
        // by pitch then yaw. Dragging a ring therefore edits exactly the component the
        // ring is drawn for, with no Euler decomposition.
        const XMFLOAT3& euler = m_gizmoDragging ? m_dragStartRotation : transform->rotation;
        const XMMATRIX yawMtx = XMMatrixRotationY(XMConvertToRadians(euler.y));
        const XMMATRIX pitchYawMtx = XMMatrixRotationX(XMConvertToRadians(euler.x)) * yawMtx;
        XMVECTOR axisParent[3] = {XMVector3TransformNormal(XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), yawMtx),
                                  XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f),
                                  XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), pitchYawMtx)};

        // Lift the parent-space axes into world space so the rings match what the
        // viewport shows for parented entities.
        XMMATRIX parentRotation = XMMatrixIdentity();
        if (transform->parent != entt::null && registry.valid(transform->parent))
        {
            if (const ::Transform* parentTransform = registry.try_get<::Transform>(transform->parent))
            {
                XMVECTOR parentScale;
                XMVECTOR parentQuat;
                XMVECTOR parentTranslation;
                if (XMMatrixDecompose(&parentScale, &parentQuat, &parentTranslation,
                                      parentTransform->GetWorldMatrix(registry)))
                {
                    parentRotation = XMMatrixRotationQuaternion(parentQuat);
                }
            }
        }

        constexpr int kRingSegments = 48;
        const float kRingRadiusPixels = Spark::Ui::Px(76.0f);
        const float kHitPixels = Spark::Ui::Px(7.0f);
        constexpr float kRotationSnapDegrees = 15.0f;
        const ImU32 kAxisColors[3] = {Spark::Ui::Col(Spark::Ui::Role::AxisX), Spark::Ui::Col(Spark::Ui::Role::AxisY),
                                      Spark::Ui::Col(Spark::Ui::Role::AxisZ)};
        const float ringRadius = kRingRadiusPixels / basis.pixelsPerMeter;

        ImVec2 ringPoints[3][kRingSegments + 1];
        bool ringVisible[3] = {false, false, false};
        XMFLOAT3 worldAxis[3];
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        int hover = -1;
        float bestDist = kHitPixels;

        for (int axis = 0; axis < 3; axis++)
        {
            const XMVECTOR axisWorldV = XMVector3Normalize(XMVector3TransformNormal(axisParent[axis], parentRotation));
            XMStoreFloat3(&worldAxis[axis], axisWorldV);

            // Any unit vector not parallel to the axis spans the ring plane with its cross products.
            const XMVECTOR seed = std::abs(worldAxis[axis].y) > 0.9f ? XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f)
                                                                     : XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
            const XMVECTOR u = XMVector3Normalize(XMVector3Cross(axisWorldV, seed));
            const XMVECTOR v = XMVector3Cross(axisWorldV, u);

            bool visible = true;
            for (int i = 0; i <= kRingSegments; i++)
            {
                const float t = (2.0f * 3.14159265358979f * static_cast<float>(i)) / static_cast<float>(kRingSegments);
                const XMVECTOR offset =
                    XMVectorAdd(XMVectorScale(u, ringRadius * std::cos(t)), XMVectorScale(v, ringRadius * std::sin(t)));
                XMFLOAT3 point;
                XMStoreFloat3(&point, XMVectorAdd(XMLoadFloat3(&basis.worldPosition), offset));
                if (!basis.Project(point, ringPoints[axis][i]))
                {
                    visible = false;
                    break;
                }
            }
            ringVisible[axis] = visible;
            if (!visible)
            {
                continue;
            }

            for (int i = 0; i < kRingSegments; i++)
            {
                const float dist = PointToSegmentDistance(mouse, ringPoints[axis][i], ringPoints[axis][i + 1]);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    hover = axis;
                }
            }
        }

        if (!m_gizmoDragging)
        {
            m_gizmoHoverAxis = viewportHovered ? hover : -1;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        for (int axis = 0; axis < 3; axis++)
        {
            if (!ringVisible[axis])
            {
                continue;
            }
            const bool active = m_gizmoDragging && m_gizmoDragAxis == axis;
            const bool hovered = !m_gizmoDragging && m_gizmoHoverAxis == axis;
            const ImU32 color = active ? Spark::Ui::Col(Spark::Ui::Role::WarningText)
                                       : (hovered ? Spark::Ui::Col(Spark::Ui::Role::TextPrimary) : kAxisColors[axis]);
            drawList->AddPolyline(ringPoints[axis], kRingSegments + 1, color, 2.5f * Spark::Ui::Scale());
        }
        drawList->AddCircleFilled(basis.center, 3.5f * Spark::Ui::Scale(),
                                  Spark::Ui::Col(Spark::Ui::Role::TextPrimary, .78f));

        if (!m_gizmoDragging && viewportHovered && m_gizmoHoverAxis >= 0 &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_gizmoDragging = true;
            m_gizmoDragAxis = m_gizmoHoverAxis;
            m_gizmoDragEntity = selected;
            m_dragStartRotation = transform->rotation;
            m_dragStartScale = transform->scale;
            m_dragStartScreenAngle = std::atan2(mouse.y - basis.center.y, mouse.x - basis.center.x);
        }

        if (!m_gizmoDragging)
        {
            return;
        }

        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const int axis = m_gizmoDragAxis;
            if (axis >= 0 && axis < 3)
            {
                const float current = std::atan2(mouse.y - basis.center.y, mouse.x - basis.center.x);
                float deltaScreen = current - m_dragStartScreenAngle;
                while (deltaScreen > 3.14159265358979f)
                    deltaScreen -= 2.0f * 3.14159265358979f;
                while (deltaScreen < -3.14159265358979f)
                    deltaScreen += 2.0f * 3.14159265358979f;

                // ImGui's Y axis points down, so a right-handed rotation about an axis
                // aimed at the camera reads as a decreasing screen angle.
                const XMFLOAT3 toCamera = {basis.cameraPosition.x - basis.worldPosition.x,
                                           basis.cameraPosition.y - basis.worldPosition.y,
                                           basis.cameraPosition.z - basis.worldPosition.z};
                const float facing =
                    worldAxis[axis].x * toCamera.x + worldAxis[axis].y * toCamera.y + worldAxis[axis].z * toCamera.z;
                float degrees = XMConvertToDegrees(deltaScreen) * (facing > 0.0f ? -1.0f : 1.0f);
                if (m_snapEnabled)
                {
                    degrees = std::round(degrees / kRotationSnapDegrees) * kRotationSnapDegrees;
                }

                XMFLOAT3 rotation = m_dragStartRotation;
                (&rotation.x)[axis] += degrees;
                transform->rotation = rotation;
            }
        }
        else
        {
            // Commit the whole drag as one undoable command (the live preview above
            // already wrote the new value; the command records both endpoints).
            SceneEditTools::CommitEntityRotation(*m_world, m_gizmoDragEntity, m_dragStartRotation, transform->rotation);
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            m_gizmoDragEntity = entt::null;
        }
    }

    void SceneViewPanel::RenderScaleGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        using namespace DirectX;

        const ::EntityID selected = GetSelectedWorldEntity();
        if (m_gizmoDragging && selected != m_gizmoDragEntity)
        {
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
        }
        if (selected == entt::null)
        {
            return;
        }

        entt::registry& registry = m_world->GetRegistry();
        ::Transform* transform = registry.try_get<::Transform>(selected);
        if (!transform)
        {
            return;
        }

        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);

        GizmoScreenBasis basis;
        if (!ComputeGizmoScreenBasis(registry, *transform, view, proj, imgX, imgY, imgW, imgH, basis))
        {
            return;
        }

        const float kAxisPixels = Spark::Ui::Px(70.0f);
        const float kHandlePixels = Spark::Ui::Px(5.0f);
        const float kHitPixels = Spark::Ui::Px(8.0f);
        const float kPixelsPerDoubling = Spark::Ui::Px(120.0f); ///< Drag distance that doubles the axis scale.
        constexpr float kMinScale = 0.001f;
        constexpr float kScaleSnap = 0.1f;
        const XMFLOAT3 kAxisDirs[3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
        const ImU32 kAxisColors[3] = {Spark::Ui::Col(Spark::Ui::Role::AxisX), Spark::Ui::Col(Spark::Ui::Role::AxisY),
                                      Spark::Ui::Col(Spark::Ui::Role::AxisZ)};

        ImVec2 ends[3];
        ImVec2 screenDirs[3];
        int hover = -1;
        float bestDist = kHitPixels;
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        for (int i = 0; i < 3; i++)
        {
            const XMFLOAT3 tip = {basis.worldPosition.x + kAxisDirs[i].x, basis.worldPosition.y + kAxisDirs[i].y,
                                  basis.worldPosition.z + kAxisDirs[i].z};
            ImVec2 tipScreen;
            basis.Project(tip, tipScreen);
            const float dx = tipScreen.x - basis.center.x;
            const float dy = tipScreen.y - basis.center.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-3f)
            {
                ends[i] = basis.center;
                screenDirs[i] = ImVec2(0.0f, 0.0f);
                continue;
            }
            screenDirs[i] = ImVec2(dx / len, dy / len);
            ends[i] =
                ImVec2(basis.center.x + screenDirs[i].x * kAxisPixels, basis.center.y + screenDirs[i].y * kAxisPixels);

            const float dist = PointToSegmentDistance(mouse, basis.center, ends[i]);
            if (dist < bestDist)
            {
                bestDist = dist;
                hover = i;
            }
        }

        if (!m_gizmoDragging)
        {
            m_gizmoHoverAxis = viewportHovered ? hover : -1;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        for (int i = 0; i < 3; i++)
        {
            if (screenDirs[i].x == 0.0f && screenDirs[i].y == 0.0f)
            {
                continue;
            }
            const bool active = m_gizmoDragging && m_gizmoDragAxis == i;
            const bool hovered = !m_gizmoDragging && m_gizmoHoverAxis == i;
            const ImU32 color = active ? Spark::Ui::Col(Spark::Ui::Role::WarningText)
                                       : (hovered ? Spark::Ui::Col(Spark::Ui::Role::TextPrimary) : kAxisColors[i]);
            drawList->AddLine(basis.center, ends[i], color, 2.5f * Spark::Ui::Scale());
            // Box handle marks scale (as opposed to the translate gizmo's arrowhead).
            drawList->AddRectFilled(ImVec2(ends[i].x - kHandlePixels, ends[i].y - kHandlePixels),
                                    ImVec2(ends[i].x + kHandlePixels, ends[i].y + kHandlePixels), color);
        }
        drawList->AddCircleFilled(basis.center, 3.5f * Spark::Ui::Scale(),
                                  Spark::Ui::Col(Spark::Ui::Role::TextPrimary, .78f));

        if (!m_gizmoDragging && viewportHovered && m_gizmoHoverAxis >= 0 &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_gizmoDragging = true;
            m_gizmoDragAxis = m_gizmoHoverAxis;
            m_gizmoDragEntity = selected;
            m_dragStartScale = transform->scale;
            m_dragStartRotation = transform->rotation;
            m_dragStartMouseX = mouse.x;
            m_dragStartMouseY = mouse.y;
        }

        if (!m_gizmoDragging)
        {
            return;
        }

        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const int axis = m_gizmoDragAxis;
            if (axis >= 0 && axis < 3 && (screenDirs[axis].x != 0.0f || screenDirs[axis].y != 0.0f))
            {
                const float mouseDx = mouse.x - m_dragStartMouseX;
                const float mouseDy = mouse.y - m_dragStartMouseY;
                const float alongPixels = mouseDx * screenDirs[axis].x + mouseDy * screenDirs[axis].y;
                // Exponential response keeps the drag symmetric: the same pixel distance
                // in each direction doubles or halves the axis scale.
                const float factor = std::pow(2.0f, alongPixels / kPixelsPerDoubling);

                XMFLOAT3 scale = m_dragStartScale;
                float& component = (&scale.x)[axis];
                component *= factor;
                if (m_snapEnabled)
                {
                    component = std::round(component / kScaleSnap) * kScaleSnap;
                }
                if (std::abs(component) < kMinScale)
                {
                    component = component < 0.0f ? -kMinScale : kMinScale;
                }
                transform->scale = scale;
            }
        }
        else
        {
            SceneEditTools::CommitEntityScale(*m_world, m_gizmoDragEntity, m_dragStartScale, transform->scale);
            m_gizmoDragging = false;
            m_gizmoDragAxis = -1;
            m_gizmoDragEntity = entt::null;
        }
    }

    namespace
    {
        /// Clip a 3D world-space segment against the camera near plane in LH view space and project
        /// both endpoints into the viewport image rectangle [imgX..imgX+imgW, imgY..imgY+imgH].
        bool ClipAndProjectSegment(const DirectX::XMFLOAT3& aWorld, const DirectX::XMFLOAT3& bWorld,
                                   const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& proj, float imgX, float imgY,
                                   float imgW, float imgH, ImVec2& outA, ImVec2& outB)
        {
            using namespace DirectX;
            constexpr float kNearClipZ = 0.18f;

            XMVECTOR va = XMVector3TransformCoord(XMLoadFloat3(&aWorld), view);
            XMVECTOR vb = XMVector3TransformCoord(XMLoadFloat3(&bWorld), view);
            XMFLOAT3 aView{};
            XMFLOAT3 bView{};
            XMStoreFloat3(&aView, va);
            XMStoreFloat3(&bView, vb);

            if (aView.z < kNearClipZ && bView.z < kNearClipZ)
            {
                return false;
            }
            if (aView.z < kNearClipZ)
            {
                const float t = (kNearClipZ - aView.z) / (bView.z - aView.z);
                aView.x += (bView.x - aView.x) * t;
                aView.y += (bView.y - aView.y) * t;
                aView.z = kNearClipZ;
            }
            else if (bView.z < kNearClipZ)
            {
                const float t = (kNearClipZ - bView.z) / (aView.z - bView.z);
                bView.x += (aView.x - bView.x) * t;
                bView.y += (aView.y - bView.y) * t;
                bView.z = kNearClipZ;
            }

            const auto projectViewPoint = [&](const XMFLOAT3& pv, ImVec2& screen) -> bool
            {
                const XMVECTOR clip = XMVector4Transform(XMVectorSet(pv.x, pv.y, pv.z, 1.0f), proj);
                XMFLOAT4 c{};
                XMStoreFloat4(&c, clip);
                if (c.w <= 1e-4f)
                {
                    return false;
                }
                const float ndcX = c.x / c.w;
                const float ndcY = c.y / c.w;
                screen.x = imgX + (ndcX * 0.5f + 0.5f) * imgW;
                screen.y = imgY + (-ndcY * 0.5f + 0.5f) * imgH;
                return std::isfinite(screen.x) && std::isfinite(screen.y);
            };

            return projectViewPoint(aView, outA) && projectViewPoint(bView, outB);
        }
    } // namespace

    void SceneViewPanel::RenderWorldGridOverlay(float imgX, float imgY, float imgW, float imgH)
    {
        if (imgW <= 1.0f || imgH <= 1.0f)
        {
            return;
        }

        using namespace DirectX;
        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(ImVec2(imgX, imgY), ImVec2(imgX + imgW, imgY + imgH), true);

        // Snap the 3D ground grid center to 5 m blocks around the orbit target so panning keeps
        // a continuous perspective floor with minor 1 m cells and major 5 m lines.
        constexpr int kHalfExtent = 20;
        constexpr int kMajorStep = 5;
        const int centerCellX =
            static_cast<int>(std::round(m_cameraTarget.x / static_cast<float>(kMajorStep))) * kMajorStep;
        const int centerCellZ =
            static_cast<int>(std::round(m_cameraTarget.z / static_cast<float>(kMajorStep))) * kMajorStep;
        const float minX = static_cast<float>(centerCellX - kHalfExtent);
        const float maxX = static_cast<float>(centerCellX + kHalfExtent);
        const float minZ = static_cast<float>(centerCellZ - kHalfExtent);
        const float maxZ = static_cast<float>(centerCellZ + kHalfExtent);
        const float scale = Spark::Ui::Scale();

        for (int offset = -kHalfExtent; offset <= kHalfExtent; ++offset)
        {
            const int worldX = centerCellX + offset;
            const int worldZ = centerCellZ + offset;
            const float distFade = 1.0f - (std::abs(static_cast<float>(offset)) / static_cast<float>(kHalfExtent + 4));

            // Lines parallel to Z (varying X)
            {
                const float x = static_cast<float>(worldX);
                ImVec2 a{};
                ImVec2 b{};
                if (ClipAndProjectSegment({x, 0.0f, minZ}, {x, 0.0f, maxZ}, view, proj, imgX, imgY, imgW, imgH, a, b))
                {
                    if (worldX == 0)
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::AxisZ, 0.55f * distFade), 1.6f * scale);
                    }
                    else if (worldX % kMajorStep == 0)
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::BorderStrong, 0.34f * distFade),
                                          1.2f * scale);
                    }
                    else
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.28f * distFade),
                                          1.0f * scale);
                    }
                }
            }

            // Lines parallel to X (varying Z)
            {
                const float z = static_cast<float>(worldZ);
                ImVec2 a{};
                ImVec2 b{};
                if (ClipAndProjectSegment({minX, 0.0f, z}, {maxX, 0.0f, z}, view, proj, imgX, imgY, imgW, imgH, a, b))
                {
                    if (worldZ == 0)
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::AxisX, 0.55f * distFade), 1.6f * scale);
                    }
                    else if (worldZ % kMajorStep == 0)
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::BorderStrong, 0.34f * distFade),
                                          1.2f * scale);
                    }
                    else
                    {
                        drawList->AddLine(a, b, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.28f * distFade),
                                          1.0f * scale);
                    }
                }
            }
        }

        drawList->PopClipRect();
    }

    void SceneViewPanel::RenderSelectionBoundsOverlay(float imgX, float imgY, float imgW, float imgH)
    {
        const ::EntityID selected = GetSelectedWorldEntity();
        if (selected == entt::null || imgW <= 1.0f || imgH <= 1.0f)
        {
            return;
        }

        entt::registry& registry = m_world->GetRegistry();
        const ::Transform* transform = registry.try_get<::Transform>(selected);
        if (!transform)
        {
            return;
        }

        using namespace DirectX;
        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);
        const XMMATRIX worldMtx = transform->GetWorldMatrix(registry);

        static constexpr std::array<XMFLOAT3, 8> kLocalCorners = {{
            {-0.5f, -0.5f, -0.5f},
            {0.5f, -0.5f, -0.5f},
            {0.5f, 0.5f, -0.5f},
            {-0.5f, 0.5f, -0.5f},
            {-0.5f, -0.5f, 0.5f},
            {0.5f, -0.5f, 0.5f},
            {0.5f, 0.5f, 0.5f},
            {-0.5f, 0.5f, 0.5f},
        }};
        static constexpr std::array<std::pair<int, int>, 12> kEdges = {{
            {0, 1},
            {1, 2},
            {2, 3},
            {3, 0},
            {4, 5},
            {5, 6},
            {6, 7},
            {7, 4},
            {0, 4},
            {1, 5},
            {2, 6},
            {3, 7},
        }};

        std::array<XMFLOAT3, 8> worldCorners{};
        for (std::size_t i = 0; i < kLocalCorners.size(); ++i)
        {
            XMStoreFloat3(&worldCorners[i], XMVector3TransformCoord(XMLoadFloat3(&kLocalCorners[i]), worldMtx));
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(ImVec2(imgX, imgY), ImVec2(imgX + imgW, imgY + imgH), true);
        const float scale = Spark::Ui::Scale();
        const ImU32 wireCol = Spark::Ui::Col(Spark::Ui::Role::WarningText, 0.34f);
        const ImU32 bracketCol = Spark::Ui::Col(Spark::Ui::Role::WarningText, 0.94f);
        const ImU32 bracketCasing = Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.72f);

        for (const auto& [i0, i1] : kEdges)
        {
            const XMFLOAT3& c0 = worldCorners[static_cast<std::size_t>(i0)];
            const XMFLOAT3& c1 = worldCorners[static_cast<std::size_t>(i1)];
            ImVec2 a{};
            ImVec2 b{};
            if (ClipAndProjectSegment(c0, c1, view, proj, imgX, imgY, imgW, imgH, a, b))
            {
                drawList->AddLine(a, b, wireCol, 1.0f * scale);
            }

            // Crisp Unreal-style 3D corner L-bracket ticks (22% along each corner edge)
            constexpr float kStubFrac = 0.22f;
            const XMFLOAT3 stub0 = {c0.x + (c1.x - c0.x) * kStubFrac, c0.y + (c1.y - c0.y) * kStubFrac,
                                    c0.z + (c1.z - c0.z) * kStubFrac};
            const XMFLOAT3 stub1 = {c1.x + (c0.x - c1.x) * kStubFrac, c1.y + (c0.y - c1.y) * kStubFrac,
                                    c1.z + (c0.z - c1.z) * kStubFrac};
            if (ClipAndProjectSegment(c0, stub0, view, proj, imgX, imgY, imgW, imgH, a, b))
            {
                drawList->AddLine(a, b, bracketCasing, 3.6f * scale);
                drawList->AddLine(a, b, bracketCol, 2.0f * scale);
            }
            if (ClipAndProjectSegment(c1, stub1, view, proj, imgX, imgY, imgW, imgH, a, b))
            {
                drawList->AddLine(a, b, bracketCasing, 3.6f * scale);
                drawList->AddLine(a, b, bracketCol, 2.0f * scale);
            }
        }
        drawList->PopClipRect();
    }

    void SceneViewPanel::RenderSceneEntityBadges(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        if (!m_world || imgW < Spark::Ui::Px(160.0f) || imgH < Spark::Ui::Px(120.0f))
        {
            return;
        }

        using namespace DirectX;
        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);
        entt::registry& registry = m_world->GetRegistry();
        const ::EntityID selected = GetSelectedWorldEntity();

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(ImVec2(imgX, imgY), ImVec2(imgX + imgW, imgY + imgH), true);
        const float badgeRadius = Spark::Ui::Px(13.0f);
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        for (auto&& [entity] : registry.storage<entt::entity>().each())
        {
            const bool isLight = m_world->GetComponent<::LightComponent>(entity) != nullptr;
            const bool isCam = !isLight && (m_world->GetComponent<::Camera>(entity) != nullptr);
            if (!isLight && !isCam)
            {
                continue;
            }
            const ::Transform* transform = registry.try_get<::Transform>(entity);
            if (!transform)
            {
                continue;
            }

            XMFLOAT3 worldPos{};
            XMStoreFloat3(&worldPos, XMVector3TransformCoord(XMVectorZero(), transform->GetWorldMatrix(registry)));
            const XMVECTOR projected = XMVector3Project(XMLoadFloat3(&worldPos), imgX, imgY, imgW, imgH, 0.0f, 1.0f,
                                                        proj, view, XMMatrixIdentity());
            XMFLOAT3 sp{};
            XMStoreFloat3(&sp, projected);
            if (sp.z <= 0.0f || sp.z >= 1.0f)
            {
                continue;
            }

            const ImVec2 pos(sp.x, sp.y);
            const float dx = mouse.x - pos.x;
            const float dy = mouse.y - pos.y;
            const bool hovered =
                viewportHovered && !m_gizmoDragging && (dx * dx + dy * dy <= badgeRadius * badgeRadius);
            const bool isSel = (entity == selected);
            const Spark::Ui::Role accentRole = isLight ? Spark::Ui::Role::WarningText : Spark::Ui::Role::InfoText;
            const char* glyph = isLight ? ICON_FA_SUN : ICON_FA_CAMERA;

            drawList->AddCircleFilled(pos, badgeRadius, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.86f), 24);
            drawList->AddCircle(pos, badgeRadius,
                                Spark::Ui::Col(isSel || hovered ? accentRole : Spark::Ui::Role::BorderSubtle,
                                               isSel || hovered ? 0.95f : 0.75f),
                                24, (isSel ? 1.8f : 1.1f) * Spark::Ui::Scale());
            const ImVec2 gSize = ImGui::CalcTextSize(glyph);
            drawList->AddText(ImVec2(pos.x - gSize.x * 0.5f, pos.y - gSize.y * 0.5f), Spark::Ui::Col(accentRole, 0.96f),
                              glyph);

            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && m_selectionSink)
            {
                m_selectionSink->SetSelectedEntity(entity);
            }
        }
        drawList->PopClipRect();
    }

    void SceneViewPanel::RenderViewportTopOverlayBar(float imgX, float imgY, float imgW, float imgH)
    {
        if (imgW < Spark::Ui::Px(340.0f) || imgH < Spark::Ui::Px(120.0f))
        {
            return;
        }

        const char* renderModeNames[] = {"Lit", "Wireframe", "Unlit", "Normals", "Depth"};
        char modeChip[48] = {};
        std::snprintf(modeChip, sizeof(modeChip), ICON_FA_EYE "  %s", renderModeNames[static_cast<int>(m_renderMode)]);

        char msaaChip[32] = {};
        std::snprintf(msaaChip, sizeof(msaaChip), "%dx MSAA", m_msaaSamples);

        const Spark::Ui::ScopedFont smallFont(Spark::Ui::FontRole::Small);
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float margin = Spark::Ui::Px(10.0f);
        const ImVec2 pad = Spark::Ui::Px2(8.0f, 3.5f);
        const float gap = Spark::Ui::Px(5.0f);
        float cursorX = imgX + margin;
        const float topY = imgY + margin;

        const auto drawPill = [&](const char* text, Spark::Ui::Role ink, bool highlighted)
        {
            const ImVec2 ts = ImGui::CalcTextSize(text);
            const ImVec2 pMin(cursorX, topY);
            const ImVec2 pMax(cursorX + ts.x + pad.x * 2.0f, topY + ts.y + pad.y * 2.0f);
            drawList->AddRectFilled(
                pMin, pMax,
                Spark::Ui::Col(highlighted ? Spark::Ui::Role::SurfaceSelected : Spark::Ui::Role::SurfaceSunken, 0.84f),
                Spark::Ui::Px(4.0f));
            drawList->AddRect(pMin, pMax,
                              Spark::Ui::Col(highlighted ? Spark::Ui::Role::AccentFill : Spark::Ui::Role::BorderSubtle,
                                             highlighted ? 0.85f : 0.72f),
                              Spark::Ui::Px(4.0f));
            drawList->AddText(ImVec2(pMin.x + pad.x, pMin.y + pad.y), Spark::Ui::Col(ink), text);
            cursorX = pMax.x + gap;
        };

        drawPill(ICON_FA_VIDEO "  Perspective", Spark::Ui::Role::TextPrimary, false);
        drawPill(modeChip, Spark::Ui::Role::AccentText, m_renderMode != RenderMode::Shaded);
        drawPill(msaaChip, Spark::Ui::Role::TextSecondary, false);
    }

    void SceneViewPanel::RenderOrientationGizmo(float imgX, float imgY, float imgW, float imgH, bool viewportHovered)
    {
        if (imgW < Spark::Ui::Px(180.0f) || imgH < Spark::Ui::Px(140.0f))
        {
            return;
        }

        using namespace DirectX;
        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);

        const float gizmoRadius = Spark::Ui::Px(36.0f);
        const float margin = Spark::Ui::Px(12.0f);
        const ImVec2 center(imgX + imgW - margin - gizmoRadius, imgY + margin + gizmoRadius);
        const float armLen = Spark::Ui::Px(25.0f);
        const float capRadius = Spark::Ui::Px(7.8f);
        const float negCapRadius = Spark::Ui::Px(4.6f);

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddCircleFilled(center, gizmoRadius, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.78f), 32);
        drawList->AddCircle(center, gizmoRadius, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.88f), 32,
                            1.0f * Spark::Ui::Scale());

        struct AxisNode
        {
            const char* label;
            Spark::Ui::Role role;
            float vx;
            float vy;
            float vz;
            float snapYaw;
            float snapPitch;
            bool positive;
        };

        const XMFLOAT3 dirs[3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
        const char* labels[3] = {"X", "Y", "Z"};
        const Spark::Ui::Role roles[3] = {Spark::Ui::Role::AxisX, Spark::Ui::Role::AxisY, Spark::Ui::Role::AxisZ};
        const float posYaws[3] = {-1.5707963f, 0.0f, 0.0f};
        const float posPitches[3] = {0.0f, 1.48f, 0.0f};
        const float negYaws[3] = {1.5707963f, 0.0f, 3.1415926f};
        const float negPitches[3] = {0.0f, -1.48f, 0.0f};

        std::array<AxisNode, 6> nodes{};
        for (int i = 0; i < 3; ++i)
        {
            XMFLOAT3 v{};
            XMStoreFloat3(&v, XMVector3TransformNormal(XMLoadFloat3(&dirs[i]), view));
            nodes[static_cast<std::size_t>(i * 2)] = {labels[i], roles[i],   v.x,           v.y,
                                                      v.z,       posYaws[i], posPitches[i], true};
            nodes[static_cast<std::size_t>(i * 2 + 1)] = {"",   roles[i],   -v.x,          -v.y,
                                                          -v.z, negYaws[i], negPitches[i], false};
        }

        // Back-to-front Painter's sort in LH view space (larger z is farther away).
        std::sort(nodes.begin(), nodes.end(), [](const AxisNode& a, const AxisNode& b) { return a.vz > b.vz; });

        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const Spark::Ui::ScopedFont monoSmall(Spark::Ui::FontRole::MonoSmall);
        for (const AxisNode& node : nodes)
        {
            const ImVec2 tip(center.x + node.vx * armLen, center.y - node.vy * armLen);
            const float r = node.positive ? capRadius : negCapRadius;
            const float dx = mouse.x - tip.x;
            const float dy = mouse.y - tip.y;
            const bool capHovered = viewportHovered && !m_gizmoDragging && (dx * dx + dy * dy <= r * r);
            const float depthAlpha = node.vz > 0.25f ? 0.58f : 0.98f;

            if (node.positive)
            {
                drawList->AddLine(center, tip, Spark::Ui::Col(node.role, depthAlpha), 2.1f * Spark::Ui::Scale());
                drawList->AddCircleFilled(tip, capHovered ? r + Spark::Ui::Px(1.5f) : r,
                                          Spark::Ui::Col(node.role, depthAlpha), 18);
                const ImVec2 textSize = ImGui::CalcTextSize(node.label);
                drawList->AddText(ImVec2(tip.x - textSize.x * 0.5f, tip.y - textSize.y * 0.5f),
                                  Spark::Ui::Col(Spark::Ui::Role::TextOnAccent), node.label);
            }
            else
            {
                drawList->AddCircleFilled(tip, r, Spark::Ui::Col(Spark::Ui::Role::SurfaceRaised, depthAlpha * 0.9f),
                                          14);
                drawList->AddCircle(tip, r, Spark::Ui::Col(node.role, depthAlpha * 0.85f), 14,
                                    1.4f * Spark::Ui::Scale());
            }

            if (capHovered)
            {
                drawList->AddCircle(tip, r + Spark::Ui::Px(2.0f), Spark::Ui::Col(Spark::Ui::Role::TextPrimary), 18,
                                    1.2f * Spark::Ui::Scale());
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    SetCameraPreset(node.snapYaw, node.snapPitch);
                }
            }
        }

        drawList->AddCircleFilled(center, Spark::Ui::Px(2.5f), Spark::Ui::Col(Spark::Ui::Role::TextPrimary, 0.85f), 12);
    }

    void SceneViewPanel::RenderViewportTelemetryOverlay(float imgX, float imgY, float imgW, float imgH)
    {
        if (imgW < Spark::Ui::Px(240.0f) || imgH < Spark::Ui::Px(100.0f))
        {
            return;
        }

        const float cosP = std::cos(m_cameraPitch);
        const float eyeX = m_cameraTarget.x - cosP * std::sin(m_cameraYaw) * m_cameraDistance;
        const float eyeY = m_cameraTarget.y - (-std::sin(m_cameraPitch)) * m_cameraDistance;
        const float eyeZ = m_cameraTarget.z - cosP * std::cos(m_cameraYaw) * m_cameraDistance;

        char hud[192] = {};
        std::snprintf(hud, sizeof(hud), "XYZ (%.1f, %.1f, %.1f)  |  Snap %.2g m  |  %u/%u drawn  |  %dx%d",
                      static_cast<double>(eyeX), static_cast<double>(eyeY), static_cast<double>(eyeZ),
                      static_cast<double>(m_snapEnabled ? m_snapSize : 1.0f), m_lastRenderStats.drawn,
                      m_lastRenderStats.candidates, m_renderTextureWidth, m_renderTextureHeight);

        const Spark::Ui::ScopedFont monoSmall(Spark::Ui::FontRole::MonoSmall);
        const ImVec2 textSize = ImGui::CalcTextSize(hud);
        const ImVec2 pad = Spark::Ui::Px2(9.0f, 4.0f);
        const float margin = Spark::Ui::Px(10.0f);
        const ImVec2 boxMin(imgX + margin, imgY + imgH - margin - textSize.y - pad.y * 2.0f);
        const ImVec2 boxMax(boxMin.x + textSize.x + pad.x * 2.0f, boxMin.y + textSize.y + pad.y * 2.0f);

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(boxMin, boxMax, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken, 0.84f),
                                Spark::Ui::Px(4.0f));
        drawList->AddRect(boxMin, boxMax, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.82f), Spark::Ui::Px(4.0f));
        drawList->AddText(ImVec2(boxMin.x + pad.x, boxMin.y + pad.y), Spark::Ui::Col(Spark::Ui::Role::TextSecondary),
                          hud);
    }

    namespace
    {
        struct alignas(16) StudioFrameConstants
        {
            DirectX::XMFLOAT4X4 ViewProj;
            DirectX::XMFLOAT4X4 InvViewProj;
            DirectX::XMFLOAT4 CameraPosAndMode;
            DirectX::XMFLOAT4 SunDirAndGrid;
            DirectX::XMFLOAT4 SkyZenith;
            DirectX::XMFLOAT4 SkyHorizon;
            DirectX::XMFLOAT4 GroundAbyss;
            DirectX::XMFLOAT4 GridParams;
            DirectX::XMFLOAT4 ShadowCasterPosType[16];
            DirectX::XMFLOAT4 ShadowCasterHalfExtentsYaw[16];
        };

        struct alignas(16) StudioObjectConstants
        {
            DirectX::XMFLOAT4X4 World;
            DirectX::XMFLOAT4X4 WorldInvTranspose;
            DirectX::XMFLOAT4 BaseColor;
            DirectX::XMFLOAT4 MaterialParams; // x: metallic, y: roughness, z: hasTexture, w: surfaceStyle
            DirectX::XMFLOAT4 UVScaleOffset;
            DirectX::XMFLOAT4 ExtraMaterialFlags; // x: hasNormalMap, y: hasRoughnessMap, z: isSprite, w: reserved
        };

        struct StudioVertex
        {
            DirectX::XMFLOAT3 position;
            DirectX::XMFLOAT3 normal;
            DirectX::XMFLOAT2 uv;
        };
        static_assert(sizeof(StudioVertex) == 32, "StudioVertex must match m_studioMeshLayout");

        struct StudioSpriteDraw
        {
            ::EntityID entity = entt::null;
            const ::Transform* transform = nullptr;
            const ::SpriteRenderer* sprite = nullptr;
            DirectX::XMFLOAT2 uvScale{1.0f, 1.0f};
            DirectX::XMFLOAT2 uvOffset{0.0f, 0.0f};
            DirectX::XMFLOAT2 size{1.0f, 1.0f};
            DirectX::XMFLOAT2 pivot{0.5f, 0.5f};
        };

        bool ResolveStudioSpriteDraw(::EntityID entity, const ::Transform& transform, const ::SpriteRenderer& sprite,
                                     StudioSpriteDraw& out)
        {
            const DirectX::XMFLOAT4& rect = sprite.sourceRect;
            if (!std::isfinite(rect.x) || !std::isfinite(rect.y) || !std::isfinite(rect.z) || !std::isfinite(rect.w))
            {
                return false;
            }
            const float u0 = std::clamp(rect.x, 0.0f, 1.0f);
            const float v0 = std::clamp(rect.y, 0.0f, 1.0f);
            const float u1 = std::clamp(rect.z, 0.0f, 1.0f);
            const float v1 = std::clamp(rect.w, 0.0f, 1.0f);
            if (u1 <= u0 || v1 <= v0)
            {
                return false;
            }

            const float uvWidth = u1 - u0;
            const float uvHeight = v1 - v0;
            out.entity = entity;
            out.transform = &transform;
            out.sprite = &sprite;
            out.uvScale = {sprite.flipX ? -uvWidth : uvWidth, sprite.flipY ? uvHeight : -uvHeight};
            out.uvOffset = {sprite.flipX ? u1 : u0, sprite.flipY ? v0 : v1};

            if (sprite.pixelsPerUnit > 0.0f && std::isfinite(sprite.pixelsPerUnit))
            {
                if (sprite.textureWidth > 0)
                    out.size.x = static_cast<float>(sprite.textureWidth) * uvWidth / sprite.pixelsPerUnit;
                if (sprite.textureHeight > 0)
                    out.size.y = static_cast<float>(sprite.textureHeight) * uvHeight / sprite.pixelsPerUnit;
            }
            if (!std::isfinite(out.size.x) || out.size.x <= 0.0f)
                out.size.x = 1.0f;
            if (!std::isfinite(out.size.y) || out.size.y <= 0.0f)
                out.size.y = 1.0f;

            out.pivot.x = std::isfinite(sprite.pivot.x) ? std::clamp(sprite.pivot.x, 0.0f, 1.0f) : 0.5f;
            out.pivot.y = std::isfinite(sprite.pivot.y) ? std::clamp(sprite.pivot.y, 0.0f, 1.0f) : 0.5f;
            return true;
        }

        bool CreateSmoothStudioSphereBuffers(ID3D11Device* device, ID3D11Buffer** outVB, ID3D11Buffer** outIB,
                                             UINT& outIndexCount)
        {
            constexpr int kSlices = 48;
            constexpr int kStacks = 32;
            constexpr float kRadius = 0.5f;
            constexpr float kPi = 3.14159265358979323846f;

            std::vector<StudioVertex> vertices;
            std::vector<uint32_t> indices;
            vertices.reserve(static_cast<std::size_t>((kStacks - 1) * (kSlices + 1) + 2));
            indices.reserve(static_cast<std::size_t>(kSlices * 6 + (kStacks - 2) * kSlices * 6));

            // North pole vertex (index 0) — exact analytical +Y normal, zero degenerate cap triangles.
            vertices.push_back({{0.0f, kRadius, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.0f}});

            for (int stack = 1; stack < kStacks; ++stack)
            {
                const float v = static_cast<float>(stack) / static_cast<float>(kStacks);
                const float phi = kPi * v;
                const float sinPhi = std::sin(phi);
                const float cosPhi = std::cos(phi);
                for (int slice = 0; slice <= kSlices; ++slice)
                {
                    const float u = static_cast<float>(slice) / static_cast<float>(kSlices);
                    const float theta = 2.0f * kPi * u;
                    const float nx = sinPhi * std::cos(theta);
                    const float ny = cosPhi;
                    const float nz = sinPhi * std::sin(theta);
                    vertices.push_back({{kRadius * nx, kRadius * ny, kRadius * nz}, {nx, ny, nz}, {u, v}});
                }
            }

            const uint32_t southPoleIndex = static_cast<uint32_t>(vertices.size());
            vertices.push_back({{0.0f, -kRadius, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.5f, 1.0f}});

            constexpr uint32_t kRingStride = static_cast<uint32_t>(kSlices + 1);
            // North pole fan (ring 1 starts at vertex 1)
            for (uint32_t s = 0; s < static_cast<uint32_t>(kSlices); ++s)
            {
                indices.push_back(0u);
                indices.push_back(1u + s + 1u);
                indices.push_back(1u + s);
            }

            // Interior latitude quads
            for (uint32_t r = 0; r < static_cast<uint32_t>(kStacks - 2); ++r)
            {
                const uint32_t row0 = 1u + r * kRingStride;
                const uint32_t row1 = row0 + kRingStride;
                for (uint32_t s = 0; s < static_cast<uint32_t>(kSlices); ++s)
                {
                    indices.push_back(row0 + s);
                    indices.push_back(row0 + s + 1u);
                    indices.push_back(row1 + s + 1u);

                    indices.push_back(row0 + s);
                    indices.push_back(row1 + s + 1u);
                    indices.push_back(row1 + s);
                }
            }

            // South pole fan
            const uint32_t lastRow = 1u + static_cast<uint32_t>(kStacks - 2) * kRingStride;
            for (uint32_t s = 0; s < static_cast<uint32_t>(kSlices); ++s)
            {
                indices.push_back(lastRow + s);
                indices.push_back(lastRow + s + 1u);
                indices.push_back(southPoleIndex);
            }

            D3D11_BUFFER_DESC vbDesc = {};
            vbDesc.Usage = D3D11_USAGE_IMMUTABLE;
            vbDesc.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(StudioVertex));
            vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA vbInit = {vertices.data(), 0, 0};
            if (FAILED(device->CreateBuffer(&vbDesc, &vbInit, outVB)))
            {
                return false;
            }

            D3D11_BUFFER_DESC ibDesc = {};
            ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
            ibDesc.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
            ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA ibInit = {indices.data(), 0, 0};
            if (FAILED(device->CreateBuffer(&ibDesc, &ibInit, outIB)))
            {
                return false;
            }

            outIndexCount = static_cast<UINT>(indices.size());
            return true;
        }

        bool CompileInlineShader(const char* src, const char* entry, const char* target, ID3DBlob** outBlob)
        {
            ComPtr<ID3DBlob> err;
            const HRESULT hr =
                D3DCompile(src, std::strlen(src), "StudioViewport.hlsl", nullptr, nullptr, entry, target,
                           D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outBlob, &err);
            if (FAILED(hr))
            {
                if (err)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Editor, "StudioViewport shader (%s) compile error: %s", entry,
                                    static_cast<const char*>(err->GetBufferPointer()));
                }
                return false;
            }
            return true;
        }

        // Split into two string_view chunks (< 10 KB each) because MSVC C2026 caps a single C++ string
        // literal token at 16,380 bytes.
        constexpr std::string_view kStudioViewportHlslPartA = R"(
            cbuffer StudioFrameCB : register(b0)
            {
                matrix ViewProj;
                matrix InvViewProj;
                float4 CameraPosAndMode;
                float4 SunDirAndGrid;
                float4 SkyZenith;
                float4 SkyHorizon;
                float4 GroundAbyss;
                float4 GridParams; // x: centerX, y: centerZ, z: casterCount, w: platformTopY
                float4 ShadowCasterPosType[16]; // xyz: worldCenter, w: shape (0=box, 1=sphere, 2=cylinder)
                float4 ShadowCasterHalfExtentsYaw[16]; // xyz: worldHalfExtents, w: yawRadians
            };

            cbuffer StudioObjectCB : register(b1)
            {
                matrix World;
                matrix WorldInvTranspose;
                float4 BaseColor;
                float4 MaterialParams; // x: metallic, y: roughness, z: hasTexture, w: style (0=prop, 1=floor, 2=sphere, 3=selectedProp, 4=sprite)
                float4 UVScaleOffset;
                float4 ExtraMaterialFlags; // x: hasNormalMap, y: hasRoughnessMap, z: isSprite, w: reserved
            };

            Texture2D MainTex : register(t0);
            Texture2D NormalTex : register(t1);
            Texture2D RoughnessTex : register(t2);
            SamplerState MainSamp : register(s0);

            float3 ACESFilmic(float3 x)
            {
                const float a = 2.51f;
                const float b = 0.03f;
                const float c = 2.43f;
                const float d = 0.59f;
                const float e = 0.14f;
                return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
            }

            float ComputeContactShadow(float3 worldPos)
            {
                int count = (int)GridParams.z;
                float occ = 0.0f;
                [loop]
                for (int i = 0; i < count; ++i)
                {
                    float3 center = ShadowCasterPosType[i].xyz;
                    float3 halfExt = ShadowCasterHalfExtentsYaw[i].xyz;
                    float bottomY = center.y - halfExt.y;
                    float footprint = max(halfExt.x, halfExt.z) * 1.24f;
                    float dy = worldPos.y - bottomY;
                    if (dy > -0.30f && dy < 0.22f)
                    {
                        float2 dXZ = worldPos.xz - center.xz;
                        float heightSpread = 1.0f + max(0.0f, -dy) * 0.9f;
                        float r = max(0.22f, footprint * heightSpread);
                        float falloff = exp(-dot(dXZ, dXZ) / (r * r * 0.62f));
                        occ = max(occ, falloff * 0.34f);
                    }
                }
                return occ;
            }

            float ComputeDirectionalSunShadow(float3 worldPos, float3 L)
            {
                if (L.y <= 0.05f)
                {
                    return 0.0f;
                }
                int count = (int)GridParams.z;
                float3 rayStart = worldPos + float3(0.0f, 0.005f, 0.0f);
                float shadow = 0.0f;

                [loop]
                for (int i = 0; i < count; ++i)
                {
                    float4 posType = ShadowCasterPosType[i];
                    float4 extYaw = ShadowCasterHalfExtentsYaw[i];
                    float3 H = max(extYaw.xyz, float3(0.02f, 0.02f, 0.02f));
                    float yaw = extYaw.w;
                    float cy = cos(yaw);
                    float sy = sin(yaw);

                    float3 rel = rayStart - posType.xyz;
                    float3 O = float3(rel.x * cy - rel.z * sy, rel.y, rel.x * sy + rel.z * cy);
                    float3 D = float3(L.x * cy - L.z * sy, L.y, L.x * sy + L.z * cy);

                    float shape = posType.w;
                    float signedDist = 10.0f;
                    float tBest = 0.0f;

                    if (shape > 0.5f && shape < 1.5f)
                    {
                        float3 Os = O / H;
                        float3 Ds = D / H;
                        float d2 = max(dot(Ds, Ds), 1e-6f);
                        tBest = -dot(Os, Ds) / d2;
                        if (tBest > 0.005f)
                        {
                            float3 Qs = Os + tBest * Ds;
                            float rMean = (H.x + H.y + H.z) * 0.3333333f;
                            signedDist = (length(Qs) - 1.0f) * rMean;
                        }
                    }
                    else if (shape >= 1.5f)
                    {
                        float rXZ = 0.5f * (H.x + H.z);
                        float a = dot(D.xz, D.xz);
                        float b = dot(O.xz, D.xz);
                        float c = dot(O.xz, O.xz) - rXZ * rXZ;
                        float safeDy = (D.y >= 0.0f ? 1.0f : -1.0f) * max(abs(D.y), 1e-5f);
                        float ty0 = (-H.y - O.y) / safeDy;
                        float ty1 = ( H.y - O.y) / safeDy;
                        float tEnter = min(ty0, ty1);
                        float tExit = max(ty0, ty1);
                        bool hitCyl = false;
                        if (a > 1e-6f)
                        {
                            float disc = b * b - a * c;
                            if (disc >= 0.0f)
                            {
                                float sDisc = sqrt(disc);
                                float tc0 = (-b - sDisc) / a;
                                float tc1 = (-b + sDisc) / a;
                                tEnter = max(tEnter, min(tc0, tc1));
                                tExit = min(tExit, max(tc0, tc1));
                                hitCyl = (tExit > max(tEnter, 0.0f));
                            }
                        }
                        else if (c <= 0.0f)
                        {
                            hitCyl = (tExit > max(tEnter, 0.0f));
                        }

                        if (hitCyl)
                        {
                            tBest = 0.5f * (max(tEnter, 0.0f) + tExit);
                        }
                        else
                        {
                            tBest = max(0.0f, -dot(O, D));
                            [unroll]
                            for (int k = 0; k < 4; ++k)
                            {
                                float3 pRay = O + tBest * D;
                                float rLen = length(pRay.xz);
                                float2 clampedXZ = (rLen > rXZ && rLen > 1e-6f) ? (pRay.xz * (rXZ / rLen)) : pRay.xz;
                                float3 closestPt = float3(clampedXZ.x, clamp(pRay.y, -H.y, H.y), clampedXZ.y);
                                tBest = max(0.0f, dot(closestPt - O, D));
                            }
                        }

                        if (tBest > 0.005f)
                        {
                            float3 Q = O + tBest * D;
                            float2 dCyl = float2(length(Q.xz) - rXZ, abs(Q.y) - H.y);
                            signedDist = min(max(dCyl.x, dCyl.y), 0.0f) + length(max(dCyl, float2(0.0f, 0.0f)));
                        }
                    }
                    else
                    {
                        float3 signD = float3(D.x >= 0.0f ? 1.0f : -1.0f,
                                              D.y >= 0.0f ? 1.0f : -1.0f,
                                              D.z >= 0.0f ? 1.0f : -1.0f);
                        float3 safeD = signD * max(abs(D), float3(1e-5f, 1e-5f, 1e-5f));
                        float3 t0 = (-H - O) / safeD;
                        float3 t1 = ( H - O) / safeD;
                        float3 tMin3 = min(t0, t1);
                        float3 tMax3 = max(t0, t1);
                        float tEnter = max(max(tMin3.x, tMin3.y), tMin3.z);
                        float tExit = min(min(tMax3.x, tMax3.y), tMax3.z);

                        if (tExit > max(tEnter, 0.0f))
                        {
                            tBest = 0.5f * (max(tEnter, 0.0f) + tExit);
                            float3 q = abs(O + tBest * D) - H;
                            signedDist = max(q.x, max(q.y, q.z));
                        }
                        else
                        {
                            tBest = max(0.0f, -dot(O, D));
                            [unroll]
                            for (int k = 0; k < 4; ++k)
                            {
                                float3 closestPt = clamp(O + tBest * D, -H, H);
                                tBest = max(0.0f, dot(closestPt - O, D));
                            }
                            if (tBest > 0.005f)
                            {
                                float3 q = abs(O + tBest * D) - H;
                                signedDist = length(max(q, float3(0.0f, 0.0f, 0.0f)));
                            }
                        }
                    }

                    if (tBest > 0.005f)
                    {
                        float penumbra = 0.018f + 0.044f * clamp(tBest, 0.0f, 14.0f);
                        float casterShadow = 1.0f - smoothstep(-penumbra, penumbra, signedDist);
                        casterShadow *= saturate(tBest * 20.0f);
                        shadow = max(shadow, casterShadow);
                    }
                }
                return saturate(shadow);
            }
        )";

        constexpr std::string_view kStudioViewportHlslPartB = R"(
            struct SkyVSOut
            {
                float4 Position : SV_POSITION;
                float2 Ndc : TEXCOORD0;
            };

            SkyVSOut SkyVS(uint vid : SV_VertexID)
            {
                SkyVSOut o;
                float2 uv = float2((vid << 1) & 2, vid & 2);
                o.Ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
                o.Position = float4(o.Ndc, 1.0f, 1.0f);
                return o;
            }

            float4 SkyPS(SkyVSOut input) : SV_TARGET
            {
                float4 nearW = mul(float4(input.Ndc, 0.0f, 1.0f), InvViewProj);
                float4 farW  = mul(float4(input.Ndc, 1.0f, 1.0f), InvViewProj);
                float3 p0 = nearW.xyz / max(abs(nearW.w), 1e-6f);
                float3 p1 = farW.xyz  / max(abs(farW.w), 1e-6f);
                float3 ray = normalize(p1 - p0);

                float up = ray.y;
                float3 sky;
                if (up >= 0.0f)
                {
                    float t = pow(saturate(up), 0.50f);
                    sky = lerp(SkyHorizon.rgb, SkyZenith.rgb, t);
                    float sunDot = saturate(dot(ray, normalize(SunDirAndGrid.xyz)));
                    sky += float3(1.00f, 0.90f, 0.72f) * (pow(sunDot, 28.0f) * 0.18f + pow(sunDot, 320.0f) * 0.55f);
                }
                else
                {
                    float downT = 1.0f - exp(up * 9.5f);
                    sky = lerp(SkyHorizon.rgb * 0.88f, GroundAbyss.rgb, saturate(downT));
                }

                // Luminous aerial horizon mist band
                float horizonGlow = exp(-abs(up) * 18.0f);
                sky = lerp(sky, SkyHorizon.rgb * 1.10f, horizonGlow * 0.25f);
                return float4(saturate(sky), 1.0f);
            }

            struct MeshVSIn
            {
                float3 Position : POSITION;
                float3 Normal   : NORMAL;
                float2 TexCoord : TEXCOORD0;
            };

            struct MeshVSOut
            {
                float4 Position : SV_POSITION;
                float3 WorldPos : TEXCOORD0;
                float3 Normal   : TEXCOORD1;
                float2 TexCoord : TEXCOORD2;
            };

            MeshVSOut StudioMeshVS(MeshVSIn input)
            {
                MeshVSOut o;
                float4 wp = mul(float4(input.Position, 1.0f), World);
                o.WorldPos = wp.xyz;
                o.Position = mul(wp, ViewProj);
                // Enforce exact analytical spherical normals when rendering studio spheres (style == 2)
                float3 objN = (abs(MaterialParams.w - 2.0f) < 0.1f && dot(input.Position, input.Position) > 1e-6f)
                                  ? normalize(input.Position)
                                  : input.Normal;
                float3 worldN = mul(objN, (float3x3)WorldInvTranspose);
                float nLen2 = dot(worldN, worldN);
                o.Normal = (nLen2 > 1e-12f) ? (worldN * rsqrt(nLen2)) : float3(0.0f, 1.0f, 0.0f);
                o.TexCoord = input.TexCoord * UVScaleOffset.xy + UVScaleOffset.zw;
                return o;
            }

            float TriplanarGridLine(float3 wp, float3 nAbs, float scale, float widthPx)
            {
                float2 cX = wp.zy * scale;
                float2 cY = wp.xz * scale;
                float2 cZ = wp.xy * scale;
                float2 gX = abs(frac(cX - 0.5f) - 0.5f) / max(fwidth(cX) * widthPx, 1e-4f);
                float2 gY = abs(frac(cY - 0.5f) - 0.5f) / max(fwidth(cY) * widthPx, 1e-4f);
                float2 gZ = abs(frac(cZ - 0.5f) - 0.5f) / max(fwidth(cZ) * widthPx, 1e-4f);
                float lX = 1.0f - saturate(min(gX.x, gX.y));
                float lY = 1.0f - saturate(min(gY.x, gY.y));
                float lZ = 1.0f - saturate(min(gZ.x, gZ.y));
                return lX * nAbs.x + lY * nAbs.y + lZ * nAbs.z;
            }

            float2 EnvBRDFApprox(float roughness, float NdotV)
            {
                const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
                const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
                float4 r = roughness * c0 + c1;
                float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
                return float2(-1.04f, 1.04f) * a004 + r.zw;
            }
        )";

        constexpr std::string_view kStudioViewportHlslPartC = R"(
            float4 StudioMeshPS(MeshVSOut input) : SV_TARGET
            {
                int mode = (int)(CameraPosAndMode.w + 0.5f);
                float3 toCam = CameraPosAndMode.xyz - input.WorldPos;
                float dist = length(toCam);
                float3 V = toCam / max(dist, 1e-5f);

                float nLen2 = dot(input.Normal, input.Normal);
                float3 N = (nLen2 > 1e-12f) ? (input.Normal * rsqrt(nLen2)) : float3(0.0f, 1.0f, 0.0f);
                if (dot(N, V) < 0.0f)
                {
                    N = -N;
                }

                // Evaluate screen-space derivatives in uniform control flow for cotangent normal mapping
                // and Kaplanyan geometric specular antialiasing.
                float3 dp1 = ddx(input.WorldPos);
                float3 dp2 = ddy(input.WorldPos);
                float2 duv1 = ddx(input.TexCoord);
                float2 duv2 = ddy(input.TexCoord);
                float4 mainSample = MainTex.Sample(MainSamp, input.TexCoord);
                float3 normalSample = NormalTex.Sample(MainSamp, input.TexCoord).xyz;
                float roughnessSample = RoughnessTex.Sample(MainSamp, input.TexCoord).r;

                if (ExtraMaterialFlags.x > 0.5f)
                {
                    float3 nTS = normalSample * 2.0f - 1.0f;
                    float3 dp2perp = cross(dp2, N);
                    float3 dp1perp = cross(N, dp1);
                    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
                    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
                    float maxLen2 = max(dot(T, T), dot(B, B));
                    float invMax = (maxLen2 > 1e-10f) ? rsqrt(maxLen2) : 0.0f;
                    float3x3 TBN = float3x3(T * invMax, B * invMax, N);
                    float3 perturbed = mul(nTS, TBN);
                    float pLen2 = dot(perturbed, perturbed);
                    if (pLen2 > 1e-8f)
                    {
                        N = perturbed * rsqrt(pLen2);
                    }
                }

                float3 dndu = ddx(N);
                float3 dndv = ddy(N);
                float normalVariance = 0.25f * (dot(dndu, dndu) + dot(dndv, dndv));

                if (mode == 3) // Normals
                {
                    return float4(N * 0.5f + 0.5f, 1.0f);
                }
                if (mode == 4) // Depth
                {
                    float d = 1.0f / (1.0f + dist * 0.065f);
                    return float4(d, d * 0.98f, d * 1.02f, 1.0f);
                }
                if (mode == 1) // Wireframe crisp cyan-amber line
                {
                    return float4(0.95f, 0.72f, 0.30f, 1.0f);
                }

                float3 albedo = BaseColor.rgb;
                float alpha = BaseColor.a;
                float style = MaterialParams.w;
                bool isSprite = (ExtraMaterialFlags.z > 0.5f) || (style > 3.5f);

                if (isSprite)
                {
                    if (MaterialParams.z > 0.5f)
                    {
                        albedo *= mainSample.rgb;
                        alpha *= mainSample.a;
                    }
                    return float4(saturate(albedo), saturate(alpha));
                }

                if (MaterialParams.z > 0.5f)
                {
                    albedo *= mainSample.rgb;
                    alpha *= mainSample.a;
                }
                else
                {
                    // UE5 WorldGridMaterial-inspired architectural triplanar blockout detail
                    float3 nW = abs(N);
                    nW /= max(nW.x + nW.y + nW.z, 1e-4f);
                    float3 cell = floor(input.WorldPos * 1.0f + 0.001f);
                    float checker = fmod(abs(cell.x + cell.y + cell.z), 2.0f);

                    if (style > 0.5f && style < 1.5f)
                    {
                        // Architectural courtyard floor slab
                        albedo *= lerp(0.95f, 1.04f, checker);
                        float subLine = TriplanarGridLine(input.WorldPos, nW, 2.0f, 1.15f);
                        float majLine = TriplanarGridLine(input.WorldPos, nW, 0.5f, 1.35f);
                        albedo = lerp(albedo, albedo * 0.80f, subLine * 0.30f);
                        albedo = lerp(albedo, albedo * 1.24f, majLine * 0.38f);
                    }
                    else if (style > 1.5f && style < 2.5f)
                    {
                        // Smooth calibration sphere — clean surface to showcase GGX specular & Fresnel
                        albedo *= 1.0f;
                    }
                    else
                    {
                        // Architectural hero/prop blockout with crisp 0.5m & 1.0m measurement ticks
                        albedo *= lerp(0.965f, 1.025f, checker);
                        float minorGrid = TriplanarGridLine(input.WorldPos, nW, 2.0f, 1.10f);
                        float majorGrid = TriplanarGridLine(input.WorldPos, nW, 1.0f, 1.30f);
                        albedo = lerp(albedo, albedo * 0.84f, minorGrid * 0.25f);
                        albedo = lerp(albedo, albedo * 0.72f, majorGrid * 0.35f);
                    }
                }

                if (mode == 2) // Unlit
                {
                    return float4(saturate(albedo), alpha);
                }

                // Physically-inspired 3-point studio PBR lighting (Filament multi-scattering GGX + Specular AA)
                float metallic = saturate(MaterialParams.x);
                float baseRoughness = (ExtraMaterialFlags.y > 0.5f) ? saturate(roughnessSample) : MaterialParams.y;
                baseRoughness = clamp(baseRoughness, 0.06f, 0.98f);
                float roughness = sqrt(saturate(baseRoughness * baseRoughness + min(2.0f * normalVariance, 0.16f)));

                float3 L = normalize(SunDirAndGrid.xyz);
                float3 H = normalize(L + V);
                float NdotL = saturate(dot(N, L));
                float NdotV = max(0.001f, saturate(dot(N, V)));
                float NdotH = saturate(dot(N, H));
                float VdotH = saturate(dot(V, H));

                float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
                float3 F = F0 + (1.0f - F0) * pow(1.0f - VdotH, 5.0f);
                float a = roughness * roughness;
                float a2 = a * a;
                float denom = (NdotH * NdotH * (a2 - 1.0f) + 1.0f);
                float D = a2 / max(3.14159265f * denom * denom, 1e-4f);
                float k = (roughness + 1.0f) * (roughness + 1.0f) * 0.125f;
                float G1L = NdotL / (NdotL * (1.0f - k) + k);
                float G1V = NdotV / (NdotV * (1.0f - k) + k);
                float2 dfg = EnvBRDFApprox(roughness, NdotV);
                float dfgSum = max(dfg.x + dfg.y, 1e-4f);
                float3 energyCompensation = 1.0f + F0 * (1.0f / dfgSum - 1.0f);
                float3 specular = ((D * G1L * G1V * F) / max(4.0f * NdotL * NdotV, 0.001f)) * energyCompensation;

                float3 kD = (1.0f - F) * (1.0f - metallic);
                float3 sunColor = float3(1.00f, 0.95f, 0.87f) * 2.35f;
                float3 direct = (kD * albedo / 3.14159265f + specular) * sunColor * NdotL;

                // Cool sky back-fill light so shadow faces keep crisp 3D plane separation
                float3 fillDir = normalize(float3(-0.62f, 0.38f, 0.68f));
                float fillNdotL = saturate(dot(N, fillDir));
                float3 fillLight = kD * albedo * float3(0.46f, 0.62f, 0.88f) * 0.42f * fillNdotL;

                // Sky-to-ground hemisphere GI + grazing Fresnel environment reflection
                float hemi = N.y * 0.5f + 0.5f;
                float3 skyAmb = lerp(SkyHorizon.rgb, SkyZenith.rgb, 0.45f) * 1.15f + float3(0.14f, 0.17f, 0.22f);
                float3 gndAmb = GroundAbyss.rgb * 0.95f + float3(0.08f, 0.075f, 0.07f);
                float3 envIrradiance = lerp(gndAmb, skyAmb, hemi);
                float3 fresnelEnv = F0 * dfg.x + dfg.y;
                float3 envRefl = lerp(SkyHorizon.rgb, SkyZenith.rgb, saturate(reflect(-V, N).y * 0.5f + 0.5f)) *
                                 (0.35f + 0.55f * (1.0f - roughness));
                float3 ambient = kD * albedo * envIrradiance * 0.88f + fresnelEnv * envRefl;

                // Angled directional planar sun shadow + base contact ambient occlusion on floor receivers
                bool isFloorReceiver = (style > 0.5f && style < 1.5f);
                float sunShadow = isFloorReceiver ? ComputeDirectionalSunShadow(input.WorldPos, L) : 0.0f;
                float contactOcc = isFloorReceiver
                                       ? ComputeContactShadow(input.WorldPos)
                                       : (saturate(1.0f - max(0.0f, input.WorldPos.y - GridParams.w) * 1.6f) * 0.14f *
                                          saturate(1.0f - N.y));
                float ao = 1.0f - contactOcc;

                float directVis = (1.0f - sunShadow * 0.92f) * (1.0f - contactOcc * 0.35f);
                float skyVis = ao * (1.0f - sunShadow * 0.20f);
                float3 color = direct * directVis + (fillLight + ambient) * skyVis;

                // Subtle selected-entity rim warmth
                if (style > 2.5f && style < 3.5f)
                {
                    float rim = pow(1.0f - NdotV, 3.5f);
                    color += float3(0.95f, 0.62f, 0.18f) * rim * 0.22f;
                }

                // Aerial perspective distance fog into horizon
                float fog = 1.0f - exp(-max(0.0f, dist - 22.0f) * 0.014f);
                float3 mapped = pow(ACESFilmic(color), 1.0f / 2.2f);
                mapped = lerp(mapped, SkyHorizon.rgb, saturate(fog * 0.72f));
                return float4(saturate(mapped), alpha);
            }

            struct GridVSOut
            {
                float4 Position : SV_POSITION;
                float3 WorldPos : TEXCOORD0;
            };

            GridVSOut GridVS(uint vid : SV_VertexID)
            {
                static const float2 kQuad[6] = {
                    float2(-1.0f, -1.0f), float2(-1.0f,  1.0f), float2( 1.0f,  1.0f),
                    float2(-1.0f, -1.0f), float2( 1.0f,  1.0f), float2( 1.0f, -1.0f)
                };
                GridVSOut o;
                float3 wp = float3(GridParams.x + kQuad[vid].x * 160.0f, 0.0f, GridParams.y + kQuad[vid].y * 160.0f);
                o.WorldPos = wp;
                o.Position = mul(float4(wp, 1.0f), ViewProj);
                return o;
            }

            float4 GridPS(GridVSOut input) : SV_TARGET
            {
                float3 toCam = CameraPosAndMode.xyz - input.WorldPos;
                float dist = length(toCam);
                float3 V = toCam / max(dist, 1e-4f);

                float2 c1 = input.WorldPos.xz;
                float2 d1 = max(fwidth(c1), 1e-4f);
                float2 g1 = abs(frac(c1 - 0.5f) - 0.5f) / d1;
                float minorLine = 1.0f - saturate(min(g1.x, g1.y));

                float2 c5 = input.WorldPos.xz * 0.2f;
                float2 d5 = max(fwidth(c5), 1e-4f);
                float2 g5 = abs(frac(c5 - 0.5f) - 0.5f) / d5;
                float majorLine = 1.0f - saturate(min(g5.x, g5.y));

                float axisX = 1.0f - saturate(abs(input.WorldPos.z) / (d1.y * 1.55f));
                float axisZ = 1.0f - saturate(abs(input.WorldPos.x) / (d1.x * 1.55f));

                float angleFade = saturate(abs(V.y) * 2.5f + 0.10f);
                float distFade = exp(-dist * 0.030f) * smoothstep(155.0f, 45.0f, dist);
                float fade = angleFade * distFade;

                float contactShadow = ComputeContactShadow(input.WorldPos) * distFade;
                float sunShadow = ComputeDirectionalSunShadow(input.WorldPos, normalize(SunDirAndGrid.xyz)) * distFade;
                float groundShadow = max(contactShadow, sunShadow * 0.62f);

                float3 lineCol = float3(0.46f, 0.52f, 0.62f);
                float lineAlpha = minorLine * 0.24f;
                lineCol = lerp(lineCol, float3(0.68f, 0.75f, 0.86f), majorLine);
                lineAlpha = max(lineAlpha, majorLine * 0.48f);

                if (axisX > 0.01f)
                {
                    lineCol = lerp(lineCol, float3(0.94f, 0.30f, 0.30f), axisX);
                    lineAlpha = max(lineAlpha, axisX * 0.88f);
                }
                if (axisZ > 0.01f)
                {
                    lineCol = lerp(lineCol, float3(0.26f, 0.56f, 0.96f), axisZ);
                    lineAlpha = max(lineAlpha, axisZ * 0.88f);
                }

                lineAlpha *= fade * SunDirAndGrid.w;

                // Composite angled directional sun shadow + contact shadow beneath grid lines
                float outAlpha = saturate(groundShadow + lineAlpha * (1.0f - groundShadow * 0.38f));
                if (outAlpha < 0.003f)
                {
                    discard;
                }
                float3 outRgb = (lineCol * lineAlpha * (1.0f - groundShadow * 0.40f)) / max(outAlpha, 1e-4f);
                return float4(outRgb, outAlpha);
            }
        )";
    } // namespace

    bool SceneViewPanel::EnsureStudioPipelineResources()
    {
        if (m_studioPipelineAttempted)
        {
            return m_studioPipelineReady;
        }
        m_studioPipelineAttempted = true;
        if (!m_device)
        {
            return false;
        }

        std::string hlslSource;
        hlslSource.reserve(kStudioViewportHlslPartA.size() + kStudioViewportHlslPartB.size() +
                           kStudioViewportHlslPartC.size());
        hlslSource.append(kStudioViewportHlslPartA);
        hlslSource.append(kStudioViewportHlslPartB);
        hlslSource.append(kStudioViewportHlslPartC);
        ComPtr<ID3DBlob> skyVsBlob;
        ComPtr<ID3DBlob> skyPsBlob;
        ComPtr<ID3DBlob> meshVsBlob;
        ComPtr<ID3DBlob> meshPsBlob;
        ComPtr<ID3DBlob> gridVsBlob;
        ComPtr<ID3DBlob> gridPsBlob;
        if (!CompileInlineShader(hlslSource.c_str(), "SkyVS", "vs_5_0", &skyVsBlob) ||
            !CompileInlineShader(hlslSource.c_str(), "SkyPS", "ps_5_0", &skyPsBlob) ||
            !CompileInlineShader(hlslSource.c_str(), "StudioMeshVS", "vs_5_0", &meshVsBlob) ||
            !CompileInlineShader(hlslSource.c_str(), "StudioMeshPS", "ps_5_0", &meshPsBlob) ||
            !CompileInlineShader(hlslSource.c_str(), "GridVS", "vs_5_0", &gridVsBlob) ||
            !CompileInlineShader(hlslSource.c_str(), "GridPS", "ps_5_0", &gridPsBlob))
        {
            return false;
        }

        if (FAILED(m_device->CreateVertexShader(skyVsBlob->GetBufferPointer(), skyVsBlob->GetBufferSize(), nullptr,
                                                &m_skyVS)) ||
            FAILED(m_device->CreatePixelShader(skyPsBlob->GetBufferPointer(), skyPsBlob->GetBufferSize(), nullptr,
                                               &m_skyPS)) ||
            FAILED(m_device->CreateVertexShader(meshVsBlob->GetBufferPointer(), meshVsBlob->GetBufferSize(), nullptr,
                                                &m_studioMeshVS)) ||
            FAILED(m_device->CreatePixelShader(meshPsBlob->GetBufferPointer(), meshPsBlob->GetBufferSize(), nullptr,
                                               &m_studioMeshPS)) ||
            FAILED(m_device->CreateVertexShader(gridVsBlob->GetBufferPointer(), gridVsBlob->GetBufferSize(), nullptr,
                                                &m_gridVS)) ||
            FAILED(m_device->CreatePixelShader(gridPsBlob->GetBufferPointer(), gridPsBlob->GetBufferSize(), nullptr,
                                               &m_gridPS)))
        {
            return false;
        }

        const D3D11_INPUT_ELEMENT_DESC layoutDesc[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(m_device->CreateInputLayout(layoutDesc, ARRAYSIZE(layoutDesc), meshVsBlob->GetBufferPointer(),
                                               meshVsBlob->GetBufferSize(), &m_studioMeshLayout)))
        {
            return false;
        }

        D3D11_BUFFER_DESC cbDesc = {};
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cbDesc.ByteWidth = sizeof(StudioFrameConstants);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_studioFrameCB)))
        {
            return false;
        }
        cbDesc.ByteWidth = sizeof(StudioObjectConstants);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_studioObjectCB)))
        {
            return false;
        }

        D3D11_SAMPLER_DESC sampDesc = {};
        sampDesc.Filter = D3D11_FILTER_ANISOTROPIC;
        sampDesc.MaxAnisotropy = 8;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_studioSampler)))
        {
            return false;
        }

        const uint32_t whitePixel = 0xffffffffu;
        D3D11_TEXTURE2D_DESC whiteDesc = {};
        whiteDesc.Width = 1;
        whiteDesc.Height = 1;
        whiteDesc.MipLevels = 1;
        whiteDesc.ArraySize = 1;
        whiteDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        whiteDesc.SampleDesc.Count = 1;
        whiteDesc.Usage = D3D11_USAGE_IMMUTABLE;
        whiteDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA whiteInit = {&whitePixel, 4, 0};
        if (FAILED(m_device->CreateTexture2D(&whiteDesc, &whiteInit, &m_fallbackWhiteTex)) ||
            FAILED(m_device->CreateShaderResourceView(m_fallbackWhiteTex.Get(), nullptr, &m_fallbackWhiteSRV)))
        {
            return false;
        }

        D3D11_RASTERIZER_DESC rsDesc = {};
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        rsDesc.DepthClipEnable = TRUE;
        rsDesc.MultisampleEnable = TRUE;
        rsDesc.AntialiasedLineEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_solidRasterState)))
        {
            return false;
        }
        rsDesc.FillMode = D3D11_FILL_WIREFRAME;
        rsDesc.CullMode = D3D11_CULL_NONE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_wireframeRasterState)))
        {
            return false;
        }
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_noCullRasterState)))
        {
            return false;
        }

        D3D11_DEPTH_STENCIL_DESC dsDesc = {};
        dsDesc.DepthEnable = FALSE;
        dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dsDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (FAILED(m_device->CreateDepthStencilState(&dsDesc, &m_skyDepthState)))
        {
            return false;
        }
        dsDesc.DepthEnable = TRUE;
        dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(m_device->CreateDepthStencilState(&dsDesc, &m_opaqueDepthState)))
        {
            return false;
        }
        dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(m_device->CreateDepthStencilState(&dsDesc, &m_readOnlyDepthState)))
        {
            return false;
        }

        D3D11_BLEND_DESC blendDesc = {};
        blendDesc.RenderTarget[0].BlendEnable = TRUE;
        blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&blendDesc, &m_alphaBlendState)))
        {
            return false;
        }

        if (!CreateSmoothStudioSphereBuffers(m_device.Get(), &m_studioSphereVB, &m_studioSphereIB,
                                             m_studioSphereIndexCount))
        {
            return false;
        }

        m_studioPipelineReady = true;
        return true;
    }

    void SceneViewPanel::RenderStudioViewportPass()
    {
        using namespace DirectX;

        XMMATRIX view;
        XMMATRIX proj;
        ComputeCameraMatrices(view, proj);
        const XMMATRIX viewProj = view * proj;
        XMVECTOR vpDet = XMVectorZero();
        const XMMATRIX rawInvViewProj = XMMatrixInverse(&vpDet, viewProj);
        const XMMATRIX invViewProj = (XMVectorGetX(XMVectorAbs(vpDet)) > 1e-8f) ? rawInvViewProj : XMMatrixIdentity();
        XMVECTOR vDet = XMVectorZero();
        const XMMATRIX rawInvView = XMMatrixInverse(&vDet, view);
        const XMMATRIX invView = (XMVectorGetX(XMVectorAbs(vDet)) > 1e-8f) ? rawInvView : XMMatrixIdentity();
        XMFLOAT3 camPos{};
        XMStoreFloat3(&camPos, invView.r[3]);

        // Derive directional sun angle from the scene's first Directional Light if present
        XMFLOAT3 sunDir = {0.48f, 0.76f, -0.44f};
        for (auto lightEntity : m_world->GetEntitiesWith<::Transform, ::LightComponent>())
        {
            const ::LightComponent* lc = m_world->GetComponent<::LightComponent>(lightEntity);
            const ::Transform* lt = m_world->GetComponent<::Transform>(lightEntity);
            if (lc && lt && lc->type == ::LightComponent::Type::Directional)
            {
                const float pitchRad = XMConvertToRadians(lt->rotation.x);
                const float yawRad = XMConvertToRadians(lt->rotation.y);
                if (std::abs(lt->rotation.x) > 0.1f || std::abs(lt->rotation.y) > 0.1f)
                {
                    const float cp = std::cos(pitchRad);
                    XMVECTOR dir = XMVector3Normalize(XMVectorSet(
                        -cp * std::sin(yawRad), std::max(0.28f, std::sin(pitchRad)), -cp * std::cos(yawRad), 0.0f));
                    XMStoreFloat3(&sunDir, dir);
                }
                break;
            }
        }

        // Collect non-floor 3D shadow casters (center, shape type, half-extents, yaw) for analytical
        // angled directional sun shadows + soft ground contact AO.
        StudioFrameConstants frameCB = {};
        XMStoreFloat4x4(&frameCB.ViewProj, XMMatrixTranspose(viewProj));
        XMStoreFloat4x4(&frameCB.InvViewProj, XMMatrixTranspose(invViewProj));
        frameCB.CameraPosAndMode = {camPos.x, camPos.y, camPos.z, static_cast<float>(m_renderMode)};
        frameCB.SunDirAndGrid = {sunDir.x, sunDir.y, sunDir.z, m_showGrid ? 1.0f : 0.0f};

        const bool isLight = Spark::Ui::ActiveTokens().appearance == Spark::Ui::Appearance::Light;
        if (isLight)
        {
            frameCB.SkyZenith = {0.20f, 0.30f, 0.44f, 1.0f};
            frameCB.SkyHorizon = {0.48f, 0.57f, 0.68f, 1.0f};
            frameCB.GroundAbyss = {0.19f, 0.22f, 0.27f, 1.0f};
        }
        else
        {
            frameCB.SkyZenith = {0.055f, 0.078f, 0.125f, 1.0f};
            frameCB.SkyHorizon = {0.155f, 0.205f, 0.285f, 1.0f};
            frameCB.GroundAbyss = {0.055f, 0.064f, 0.082f, 1.0f};
        }

        int casterCount = 0;
        float platformTopY = 0.0f;
        entt::registry& registry = m_world->GetRegistry();
        for (auto e : m_world->GetEntitiesWith<::Transform, ::MeshRenderer>())
        {
            const ::MeshRenderer* mr = m_world->GetComponent<::MeshRenderer>(e);
            const ::ActiveComponent* active = m_world->GetComponent<::ActiveComponent>(e);
            if (!mr->visible || (active && !active->active))
            {
                continue;
            }
            const ::Transform* t = m_world->GetComponent<::Transform>(e);
            const ::NameComponent* nc = m_world->GetComponent<::NameComponent>(e);
            const std::string name = nc ? nc->name : std::string{};
            const XMMATRIX wmat = t->GetWorldMatrix(registry);
            const float sx = XMVectorGetX(XMVector3Length(wmat.r[0]));
            const float sy = XMVectorGetX(XMVector3Length(wmat.r[1]));
            const float sz = XMVectorGetX(XMVector3Length(wmat.r[2]));
            const bool isFloorLike =
                (mr->meshPath == "__spark_primitive_Plane.obj" || mr->meshPath == "__spark_primitive_ground__.obj" ||
                 name.find("Ground") != std::string::npos || name.find("Floor") != std::string::npos ||
                 name.find("Platform") != std::string::npos || (sy <= 0.30f && sx >= 4.0f));
            XMFLOAT3 wp{};
            XMStoreFloat3(&wp, XMVector3TransformCoord(XMVectorZero(), wmat));
            if (isFloorLike)
            {
                platformTopY = std::max(platformTopY, wp.y + sy * 0.5f);
                continue;
            }
            if (casterCount < 16 && sx > 1e-4f && sy > 1e-4f && sz > 1e-4f)
            {
                float shapeType = 0.0f; // 0 = Box/OBB, 1 = Sphere/Ellipsoid, 2 = Cylinder
                if (mr->meshPath.find("Sphere") != std::string::npos)
                {
                    shapeType = 1.0f;
                }
                else if (mr->meshPath.find("Cylinder") != std::string::npos)
                {
                    shapeType = 2.0f;
                }
                const float yawRad = (sz > 1e-5f) ? std::atan2(XMVectorGetX(wmat.r[2]), XMVectorGetZ(wmat.r[2]))
                                                  : XMConvertToRadians(t->rotation.y);
                frameCB.ShadowCasterPosType[casterCount] = {wp.x, wp.y, wp.z, shapeType};
                frameCB.ShadowCasterHalfExtentsYaw[casterCount] = {sx * 0.5f, sy * 0.5f, sz * 0.5f, yawRad};
                ++casterCount;
            }
        }

        const float gridCenterX = std::round(m_cameraTarget.x / 5.0f) * 5.0f;
        const float gridCenterZ = std::round(m_cameraTarget.z / 5.0f) * 5.0f;
        frameCB.GridParams = {gridCenterX, gridCenterZ, static_cast<float>(casterCount), platformTopY};

        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(m_context->Map(m_studioFrameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            std::memcpy(mapped.pData, &frameCB, sizeof(frameCB));
            m_context->Unmap(m_studioFrameCB.Get(), 0);
        }

        ID3D11Buffer* frameBufs[] = {m_studioFrameCB.Get()};
        m_context->VSSetConstantBuffers(0, 1, frameBufs);
        m_context->PSSetConstantBuffers(0, 1, frameBufs);
        ID3D11SamplerState* samplers[] = {m_studioSampler.Get()};
        m_context->PSSetSamplers(0, 1, samplers);

        // Pass 1: Atmospheric Studio Skybox
        const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        m_context->OMSetBlendState(nullptr, blendFactor, 0xffffffffu);
        m_context->OMSetDepthStencilState(m_skyDepthState.Get(), 0);
        m_context->RSSetState(m_noCullRasterState.Get());
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_skyVS.Get(), nullptr, 0);
        m_context->PSSetShader(m_skyPS.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        // Pass 2: Studio PBR + UE5 WorldGridMaterial Blockout Meshes
        Spark::WorldBasicRenderStats stats{};
        const std::string projectRoot = ProjectManager::GetActiveProjectPath();
        const ::EntityID selectedEntity = GetSelectedWorldEntity();

        m_context->OMSetDepthStencilState(m_opaqueDepthState.Get(), 0);
        m_context->RSSetState(m_renderMode == RenderMode::Wireframe ? m_wireframeRasterState.Get()
                                                                    : m_solidRasterState.Get());
        m_context->IASetInputLayout(m_studioMeshLayout.Get());
        m_context->VSSetShader(m_studioMeshVS.Get(), nullptr, 0);
        m_context->PSSetShader(m_studioMeshPS.Get(), nullptr, 0);
        ID3D11Buffer* objBufs[] = {m_studioObjectCB.Get()};
        m_context->VSSetConstantBuffers(1, 1, objBufs);
        m_context->PSSetConstantBuffers(1, 1, objBufs);

        const auto safeWorldInvTranspose = [](const XMMATRIX& worldMtx) -> XMMATRIX
        {
            XMVECTOR wDet = XMVectorZero();
            const XMMATRIX wInv = XMMatrixInverse(&wDet, worldMtx);
            return (XMVectorGetX(XMVectorAbs(wDet)) > 1e-6f) ? XMMatrixTranspose(wInv) : XMMatrixIdentity();
        };

        for (auto e : m_world->GetEntitiesWith<::Transform, ::MeshRenderer>())
        {
            ++stats.candidates;
            const ::MeshRenderer* mr = m_world->GetComponent<::MeshRenderer>(e);
            const ::ActiveComponent* active = m_world->GetComponent<::ActiveComponent>(e);
            if (!mr->visible || (active && !active->active))
            {
                continue;
            }
            ++stats.visible;

            const bool useSmoothStudioSphere = (mr->meshPath == "__spark_primitive_Sphere.obj" && m_studioSphereVB &&
                                                m_studioSphereIB && m_studioSphereIndexCount > 0);
            Mesh* mesh =
                useSmoothStudioSphere ? nullptr : m_meshCache.GetOrLoad(*m_graphics, mr->meshPath, projectRoot);
            if (!useSmoothStudioSphere && (!mesh || mesh->GetIndexCount() == 0))
            {
                ++stats.rejected;
                continue;
            }

            const ::Transform* t = m_world->GetComponent<::Transform>(e);
            const XMMATRIX wmat = t->GetWorldMatrix(registry);
            const XMMATRIX wInvTrans = safeWorldInvTranspose(wmat);

            ID3D11ShaderResourceView* srv = nullptr;
            ID3D11ShaderResourceView* normalSrv = nullptr;
            ID3D11ShaderResourceView* roughnessSrv = nullptr;
            XMFLOAT2 tiling(1.0f, 1.0f);
            const bool hasExplicitMaterial = !mr->materialPath.empty();
            if (hasExplicitMaterial)
            {
                const auto materialPath = m_meshCache.ResolveAsset(projectRoot, mr->materialPath);
                if (materialPath && materialPath->nativePath.extension() == ".json")
                {
                    if (const auto* mat = m_graphics->GetOrLoadBasicMaterial(mr->materialPath, projectRoot))
                    {
                        srv = mat->srv.Get();
                        normalSrv = mat->normalSrv.Get();
                        roughnessSrv = mat->roughnessSrv.Get();
                        tiling = mat->tiling;
                    }
                }
                else if (materialPath)
                {
                    srv = m_graphics->GetOrLoadTextureSRV(materialPath->cacheKey);
                }
                else
                {
                    ++stats.rejected;
                    m_meshCache.WarnRejectedAssetOnce("material asset", mr->materialPath);
                }
            }

            const ::NameComponent* nc = m_world->GetComponent<::NameComponent>(e);
            const std::string name = nc ? nc->name : std::string{};
            const bool isFloor =
                (mr->meshPath == "__spark_primitive_Plane.obj" || mr->meshPath == "__spark_primitive_ground__.obj" ||
                 name.find("Ground") != std::string::npos || name.find("Floor") != std::string::npos ||
                 name.find("Platform") != std::string::npos ||
                 (std::abs(t->scale.y) <= 0.30f && std::abs(t->scale.x) >= 4.0f));
            const bool isSphere = mr->meshPath.find("Sphere") != std::string::npos;
            const bool isCylinder = mr->meshPath.find("Cylinder") != std::string::npos;

            XMFLOAT4 defaultAlbedo = {0.82f, 0.85f, 0.90f, 1.0f};
            float metallic = 0.08f;
            float roughness = 0.34f;
            float style = (e == selectedEntity) ? 3.0f : 0.0f;
            if (isFloor)
            {
                defaultAlbedo = isLight ? XMFLOAT4{0.34f, 0.39f, 0.46f, 1.0f} : XMFLOAT4{0.20f, 0.23f, 0.28f, 1.0f};
                metallic = 0.04f;
                roughness = 0.62f;
                style = 1.0f;
            }
            else if (isSphere)
            {
                defaultAlbedo = {0.42f, 0.64f, 0.90f, 1.0f};
                metallic = 0.42f;
                roughness = 0.20f;
                style = 2.0f;
            }
            else if (isCylinder)
            {
                defaultAlbedo = {0.80f, 0.75f, 0.68f, 1.0f};
                metallic = 0.05f;
                roughness = 0.42f;
            }

            const auto uploadObjectCB = [&](const XMFLOAT4& color, ID3D11ShaderResourceView* texSrv,
                                            ID3D11ShaderResourceView* normSrv, ID3D11ShaderResourceView* roughSrv)
            {
                StudioObjectConstants objCB = {};
                XMStoreFloat4x4(&objCB.World, XMMatrixTranspose(wmat));
                XMStoreFloat4x4(&objCB.WorldInvTranspose, XMMatrixTranspose(wInvTrans));
                objCB.BaseColor = color;
                objCB.MaterialParams = {metallic, roughness, texSrv != nullptr ? 1.0f : 0.0f, style};
                objCB.UVScaleOffset = {tiling.x, tiling.y, 0.0f, 0.0f};
                objCB.ExtraMaterialFlags = {normSrv != nullptr ? 1.0f : 0.0f, roughSrv != nullptr ? 1.0f : 0.0f, 0.0f,
                                            0.0f};
                D3D11_MAPPED_SUBRESOURCE objMap = {};
                if (SUCCEEDED(m_context->Map(m_studioObjectCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &objMap)))
                {
                    std::memcpy(objMap.pData, &objCB, sizeof(objCB));
                    m_context->Unmap(m_studioObjectCB.Get(), 0);
                }
                ID3D11ShaderResourceView* fallbackSrv = m_fallbackWhiteSRV.Get();
                ID3D11ShaderResourceView* bindSrvs[3] = {
                    texSrv ? texSrv : fallbackSrv,
                    normSrv ? normSrv : fallbackSrv,
                    roughSrv ? roughSrv : fallbackSrv,
                };
                m_context->PSSetShaderResources(0, 3, bindSrvs);
            };

            if (useSmoothStudioSphere)
            {
                uploadObjectCB(srv != nullptr ? XMFLOAT4{1.0f, 1.0f, 1.0f, 1.0f} : defaultAlbedo, srv, normalSrv,
                               roughnessSrv);
                const UINT stride = sizeof(StudioVertex);
                const UINT offset = 0;
                ID3D11Buffer* vb = m_studioSphereVB.Get();
                m_context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                m_context->IASetIndexBuffer(m_studioSphereIB.Get(), DXGI_FORMAT_R32_UINT, 0);
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->DrawIndexed(m_studioSphereIndexCount, 0, 0);
            }
            else
            {
                const auto& submeshes = mesh->GetSubmeshes();
                if (!hasExplicitMaterial && !submeshes.empty())
                {
                    for (const MeshSubmesh& submesh : submeshes)
                    {
                        uploadObjectCB(submesh.diffuseColor, nullptr, nullptr, nullptr);
                        mesh->RenderRange(m_context.Get(), submesh.indexStart, submesh.indexCount);
                    }
                }
                else
                {
                    uploadObjectCB(srv != nullptr ? XMFLOAT4{1.0f, 1.0f, 1.0f, 1.0f} : defaultAlbedo, srv, normalSrv,
                                   roughnessSrv);
                    mesh->Render(m_context.Get());
                }
            }
            ++stats.drawn;
        }

        // Unbind SRV slots 0..2 cleanly before grid & sprite passes
        ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
        m_context->PSSetShaderResources(0, 3, nullSrvs);

        // Pass 3: True Depth-Tested Derivative-AA Infinite 3D Ground Grid + Angled Sun & Contact Shadows
        if (m_showGrid && m_renderMode != RenderMode::Normals && m_renderMode != RenderMode::Depth)
        {
            m_context->OMSetBlendState(m_alphaBlendState.Get(), blendFactor, 0xffffffffu);
            m_context->OMSetDepthStencilState(m_readOnlyDepthState.Get(), 0);
            m_context->RSSetState(m_noCullRasterState.Get());
            m_context->IASetInputLayout(nullptr);
            m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_context->VSSetShader(m_gridVS.Get(), nullptr, 0);
            m_context->PSSetShader(m_gridPS.Get(), nullptr, 0);
            m_context->Draw(6, 0);
        }

        // Pass 4: Sorted 2D SpriteRenderer entities (alpha blended with read-only depth)
        std::vector<StudioSpriteDraw> spriteDraws;
        for (auto e : m_world->GetEntitiesWith<::Transform, ::SpriteRenderer>())
        {
            ++stats.candidates;
            const ::SpriteRenderer* sprite = m_world->GetComponent<::SpriteRenderer>(e);
            const ::ActiveComponent* active = m_world->GetComponent<::ActiveComponent>(e);
            if (!sprite->visible || (active && !active->active))
            {
                continue;
            }
            ++stats.visible;
            const ::Transform* transform = m_world->GetComponent<::Transform>(e);
            StudioSpriteDraw resolved{};
            if (ResolveStudioSpriteDraw(e, *transform, *sprite, resolved))
            {
                spriteDraws.push_back(resolved);
            }
            else
            {
                ++stats.rejected;
                m_meshCache.WarnRejectedAssetOnce("sprite source rectangle", std::to_string(entt::to_entity(e)));
            }
        }

        if (!spriteDraws.empty())
        {
            std::sort(spriteDraws.begin(), spriteDraws.end(),
                      [](const StudioSpriteDraw& a, const StudioSpriteDraw& b)
                      {
                          return std::tuple{a.sprite->sortingLayer, a.sprite->orderInLayer, entt::to_entity(a.entity)} <
                                 std::tuple{b.sprite->sortingLayer, b.sprite->orderInLayer, entt::to_entity(b.entity)};
                      });

            Mesh* quad = m_meshCache.GetOrLoad(*m_graphics, "__spark_primitive_sprite__.obj", {});
            if (quad && quad->GetIndexCount() != 0)
            {
                m_context->OMSetBlendState(m_alphaBlendState.Get(), blendFactor, 0xffffffffu);
                m_context->OMSetDepthStencilState(m_readOnlyDepthState.Get(), 0);
                m_context->RSSetState(m_renderMode == RenderMode::Wireframe ? m_wireframeRasterState.Get()
                                                                            : m_noCullRasterState.Get());
                m_context->IASetInputLayout(m_studioMeshLayout.Get());
                m_context->VSSetShader(m_studioMeshVS.Get(), nullptr, 0);
                m_context->PSSetShader(m_studioMeshPS.Get(), nullptr, 0);
                m_context->VSSetConstantBuffers(1, 1, objBufs);
                m_context->PSSetConstantBuffers(1, 1, objBufs);

                for (const StudioSpriteDraw& draw : spriteDraws)
                {
                    const float pivotOffsetX = (0.5f - draw.pivot.x) * draw.size.x;
                    const float pivotOffsetY = (draw.pivot.y - 0.5f) * draw.size.y;
                    const XMMATRIX spriteLocal = XMMatrixScaling(draw.size.x, 1.0f, draw.size.y) *
                                                 XMMatrixRotationX(XM_PIDIV2) *
                                                 XMMatrixTranslation(pivotOffsetX, pivotOffsetY, 0.0f);
                    const XMMATRIX worldMatrix = spriteLocal * draw.transform->GetWorldMatrix(registry);
                    const XMMATRIX worldInvTrans = safeWorldInvTranspose(worldMatrix);

                    const ::SpriteRenderer* sprite = draw.sprite;
                    ID3D11ShaderResourceView* texture = nullptr;
                    if (!sprite->texturePath.empty())
                    {
                        if (const auto texturePath = m_meshCache.ResolveAsset(projectRoot, sprite->texturePath))
                        {
                            texture = m_graphics->GetOrLoadTextureSRV(texturePath->cacheKey);
                        }
                        else
                        {
                            ++stats.rejected;
                            m_meshCache.WarnRejectedAssetOnce("sprite texture", sprite->texturePath);
                        }
                    }

                    StudioObjectConstants spriteCB = {};
                    XMStoreFloat4x4(&spriteCB.World, XMMatrixTranspose(worldMatrix));
                    XMStoreFloat4x4(&spriteCB.WorldInvTranspose, XMMatrixTranspose(worldInvTrans));
                    spriteCB.BaseColor = sprite->color;
                    spriteCB.MaterialParams = {0.0f, 1.0f, texture != nullptr ? 1.0f : 0.0f, 4.0f};
                    spriteCB.UVScaleOffset = {draw.uvScale.x, draw.uvScale.y, draw.uvOffset.x, draw.uvOffset.y};
                    spriteCB.ExtraMaterialFlags = {0.0f, 0.0f, 1.0f, 0.0f};

                    D3D11_MAPPED_SUBRESOURCE objMap = {};
                    if (SUCCEEDED(m_context->Map(m_studioObjectCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &objMap)))
                    {
                        std::memcpy(objMap.pData, &spriteCB, sizeof(spriteCB));
                        m_context->Unmap(m_studioObjectCB.Get(), 0);
                    }
                    ID3D11ShaderResourceView* fallbackSrv = m_fallbackWhiteSRV.Get();
                    ID3D11ShaderResourceView* spriteSrvs[3] = {texture ? texture : fallbackSrv, fallbackSrv,
                                                               fallbackSrv};
                    m_context->PSSetShaderResources(0, 3, spriteSrvs);
                    quad->Render(m_context.Get());
                    ++stats.drawn;
                }
                m_context->PSSetShaderResources(0, 3, nullSrvs);
            }
        }

        m_lastRenderStats = stats;
    }

#endif

} // namespace SparkEditor
