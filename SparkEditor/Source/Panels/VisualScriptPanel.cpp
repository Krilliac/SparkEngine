/**
 * @file VisualScriptPanel.cpp
 * @brief Implementation of the node-based visual scripting editor
 */

#include "VisualScriptPanel.h"
#include "../Core/EditorIcons.h"
#include "../Core/ProjectManager.h"
#include "VisualScriptStarters.h"
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <unordered_map>
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    using namespace Spark::Scripting;

    /// Variable type combo order (VariableUI::typeIndex) to pin kind.
    static constexpr PinKind kVariableKinds[] = {PinKind::Bool,   PinKind::Int,     PinKind::Float,
                                                 PinKind::String, PinKind::Vector3, PinKind::Entity};
    static constexpr const char* kVariableKindNames[] = {"Bool", "Int", "Float", "String", "Vector3", "Entity"};
    static_assert(std::size(kVariableKinds) == std::size(kVariableKindNames));

    struct PaletteCategory
    {
        std::string name;
        std::vector<const ScriptNodePaletteEntry*> entries;
    };

    static std::vector<PaletteCategory> BuildPaletteCategories()
    {
        std::vector<PaletteCategory> categories;
        std::unordered_map<std::string, size_t> categoryToIndex;
        for (const auto& entry : VisualScriptCompiler::GetNodePalette())
        {
            const std::string key = entry.category ? entry.category : "Misc";
            const auto it = categoryToIndex.find(key);
            if (it == categoryToIndex.end())
            {
                categoryToIndex[key] = categories.size();
                categories.push_back(PaletteCategory{key, {}});
            }
            categories[categoryToIndex[key]].entries.push_back(&entry);
        }
        return categories;
    }

    /// Slots of the colour-blind-safe Okabe-Ito categorical palette (Spark::Ui::CategoryColor);
    /// each name is the hue of that slot in every appearance.
    enum class CategorySlot : std::uint8_t
    {
        Orange = 0,
        SkyBlue = 1,
        BluishGreen = 2,
        Yellow = 3,
        Blue = 4,
        Vermillion = 5,
        ReddishPurple = 6,
        Grey = 7,
    };

    static ImU32 SlotColor(CategorySlot slot)
    {
        return Spark::Ui::CategoryColor(static_cast<int>(slot));
    }

    // Node colors by category
    static ImU32 GetNodeColor(ScriptNodeType type)
    {
        auto val = static_cast<uint32_t>(type);
        if (val <= 7)
        {
            return SlotColor(CategorySlot::Vermillion); // Events
        }
        if (val >= 50 && val <= 53)
        {
            return SlotColor(CategorySlot::Blue); // Flow
        }
        if (val >= 100 && val <= 108)
        {
            return SlotColor(CategorySlot::BluishGreen); // Getters
        }
        if (val >= 150 && val <= 159)
        {
            return SlotColor(CategorySlot::Orange); // Actions
        }
        if (val >= 200 && val <= 216)
        {
            return SlotColor(CategorySlot::ReddishPurple); // Math and text
        }
        if (val >= 250 && val <= 259)
        {
            return SlotColor(CategorySlot::SkyBlue); // Logic
        }
        if (val >= 300 && val <= 301)
        {
            return SlotColor(CategorySlot::Yellow); // Variables
        }
        if (val == 500)
        {
            return Spark::Ui::Col(Spark::Ui::Role::TextSecondary); // Comment
        }
        return SlotColor(CategorySlot::Grey); // Constants and anything uncategorised
    }

    static const char* GetNodeTitle(ScriptNodeType type)
    {
        return VisualScriptCompiler::GetNodeDisplayName(type);
    }

    // Pin color by kind
    static ImU32 GetPinColor(PinKind kind)
    {
        switch (kind)
        {
        case PinKind::Execution:
            return Spark::Ui::Col(Spark::Ui::Role::TextPrimary);
        case PinKind::Bool:
            return SlotColor(CategorySlot::Vermillion);
        case PinKind::Int:
            return SlotColor(CategorySlot::BluishGreen);
        case PinKind::Float:
            return SlotColor(CategorySlot::SkyBlue);
        case PinKind::String:
            return SlotColor(CategorySlot::ReddishPurple);
        case PinKind::Vector3:
            return SlotColor(CategorySlot::Yellow);
        case PinKind::Entity:
            return SlotColor(CategorySlot::Blue);
        default:
            return SlotColor(CategorySlot::Grey);
        }
    }

    // Pin label helper — returns a short label for a pin based on its kind and index
    static const char* GetPinLabel(PinKind kind, int index, bool isOutput, ScriptNodeType nodeType)
    {
        // Event outputs
        if (isOutput && index == 0 && kind == PinKind::Execution)
        {
            return "";
        }
        if (isOutput && kind == PinKind::Execution)
        {
            if (nodeType == ScriptNodeType::Branch)
            {
                return index == 0 ? "True" : "False";
            }
            if (nodeType == ScriptNodeType::ForLoop)
            {
                return index == 0 ? "Body" : "Done";
            }
            if (nodeType == ScriptNodeType::Sequence)
            {
                static const char* seqLabels[] = {"0", "1", "2", "3"};
                return (index < 4) ? seqLabels[index] : "";
            }
            return "";
        }
        // Input exec
        if (!isOutput && kind == PinKind::Execution)
        {
            return "";
        }
        // Data pins by kind
        switch (kind)
        {
        case PinKind::Bool:
            return "Bool";
        case PinKind::Int:
            return "Int";
        case PinKind::Float:
            return "Float";
        case PinKind::String:
            return "Str";
        case PinKind::Vector3:
            return "Vec3";
        case PinKind::Entity:
            return "Entity";
        default:
            return "";
        }
    }

    VisualScriptPanel::VisualScriptPanel() : EditorPanel("Visual Script", "VisualScript") {}

    bool VisualScriptPanel::Initialize()
    {
        return true;
    }

    void VisualScriptPanel::Update(float /*deltaTime*/) {}

    void VisualScriptPanel::Render()
    {
        if (!BeginPanel())
        {
            EndPanel();
            return;
        }
        // Top bar: document actions and generation results
        RenderCompileBar();

        ImGui::Separator();

        // Three-column layout
        const float available = ImGui::GetContentRegionAvail().x;
        ImGui::Columns(3, "VSColumns", true);
        // Reserve space for the toolbox and inspector, leaving the canvas the remaining width.
        ImGui::SetColumnOffset(1, std::min(available * 0.24f, Spark::Ui::Px(170.0f)));
        ImGui::SetColumnOffset(2, available - std::min(available * 0.28f, Spark::Ui::Px(220.0f)));

        // Left: Node palette
        RenderNodePalette();

        ImGui::NextColumn();

        // Center: Canvas
        if (ImGui::BeginChild("GraphCanvas", Spark::Ui::Px2(0, 0), false,
                              ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar))
        {
            RenderCanvas();
        }
        ImGui::EndChild();

        ImGui::NextColumn();

        // Right: Variables + properties
        RenderVariablesPanel();
        ImGui::Separator();
        RenderNodeProperties();

        ImGui::Columns(1);
        EndPanel();
    }

    void VisualScriptPanel::Shutdown() {}

    // ========================================================================
    // Node Palette
    // ========================================================================

    void VisualScriptPanel::RenderNodePalette()
    {
        ImGui::Text("Node Palette");

        // Search filter
        static char searchBuf[64] = "";
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##search", "Search nodes...", searchBuf, sizeof(searchBuf));
        ImGui::Separator();

        bool hasSearch = searchBuf[0] != '\0';
        std::string searchLower;
        if (hasSearch)
        {
            searchLower = searchBuf;
            std::transform(searchLower.begin(), searchLower.end(), searchLower.begin(), ::tolower);
        }

        static const auto categories = BuildPaletteCategories();
        for (const auto& category : categories)
        {
            // If searching, skip empty categories
            bool hasMatch = false;
            if (hasSearch)
            {
                for (const auto* entry : category.entries)
                {
                    std::string name = entry->displayName;
                    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
                    if (name.find(searchLower) != std::string::npos)
                    {
                        hasMatch = true;
                        break;
                    }
                }
                if (!hasMatch)
                {
                    continue;
                }
            }

            // Auto-open categories when searching
            bool open = hasSearch ? ImGui::TreeNodeEx(category.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)
                                  : ImGui::TreeNode(category.name.c_str());
            if (open)
            {
                for (const auto* entry : category.entries)
                {
                    if (hasSearch)
                    {
                        std::string name = entry->displayName;
                        std::transform(name.begin(), name.end(), name.begin(), ::tolower);
                        if (name.find(searchLower) == std::string::npos)
                        {
                            continue;
                        }
                    }
                    if (ImGui::Selectable(entry->displayName))
                    {
                        // Add node at center of canvas view
                        float cx = -m_canvasOffsetX + 300.0f;
                        float cy = -m_canvasOffsetY + 200.0f;
                        AddNodeAtPosition(entry->type, cx, cy);
                    }
                }
                ImGui::TreePop();
            }
        }
    }

    // ========================================================================
    // Canvas
    // ========================================================================

    void VisualScriptPanel::RenderCanvas()
    {
        ImVec2 canvasPos = ImGui::GetCursorScreenPos();
        ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        if (canvasSize.x <= 0 || canvasSize.y <= 0)
        {
            return;
        }
        if (m_fitCanvas)
        {
            float left = 0.0f;
            float top = 0.0f;
            float right = 1.0f;
            float bottom = 1.0f;
            for (const auto& item : m_nodes)
            {
                left = std::min(left, item.posX - 20.0f);
                top = std::min(top, item.posY - 20.0f);
                right = std::max(right, item.posX + item.width + 20.0f);
                bottom = std::max(bottom, item.posY + item.height + 40.0f);
            }
            const float fit = std::min(canvasSize.x / (right - left), canvasSize.y / (bottom - top));
            m_canvasZoom = std::clamp(fit, 0.25f, 1.0f);
            m_canvasOffsetX = -left;
            m_canvasOffsetY = -top;
            m_fitCanvas = false;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // Canvas background
        drawList->AddRectFilled(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y),
                                Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken));

        // Grid
        float gridSize = 32.0f * m_canvasZoom;
        for (float x = std::fmod(m_canvasOffsetX, gridSize); x < canvasSize.x; x += gridSize)
        {
            drawList->AddLine(ImVec2(canvasPos.x + x, canvasPos.y), ImVec2(canvasPos.x + x, canvasPos.y + canvasSize.y),
                              Spark::Ui::Col(Spark::Ui::Role::BorderSubtle));
        }
        for (float y = std::fmod(m_canvasOffsetY, gridSize); y < canvasSize.y; y += gridSize)
        {
            drawList->AddLine(ImVec2(canvasPos.x, canvasPos.y + y), ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + y),
                              Spark::Ui::Col(Spark::Ui::Role::BorderSubtle));
        }

        // Clip to canvas area
        drawList->PushClipRect(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y), true);

        // Store canvas origin for pin position calculations
        m_canvasOriginX = canvasPos.x;
        m_canvasOriginY = canvasPos.y;

        // Draw connections
        RenderConnections();

        // Draw pending connection line while dragging
        RenderPendingConnection();

        // Draw nodes
        for (int i = 0; i < static_cast<int>(m_nodes.size()); ++i)
        {
            RenderNode(i);
        }

        drawList->PopClipRect();

        // Handle canvas input (pan, zoom, context menu)
        ImGui::SetCursorScreenPos(canvasPos);
        ImGui::InvisibleButton("canvas", canvasSize);

        if (ImGui::IsItemHovered())
        {
            HandleCanvasInput();
        }

        // Context menu
        if (m_showContextMenu)
        {
            ImGui::OpenPopup("CanvasContextMenu");
            m_showContextMenu = false;
        }
        if (ImGui::BeginPopup("CanvasContextMenu"))
        {
            AddContextMenuNode();
            ImGui::EndPopup();
        }

        // Info text
        ImGui::SetCursorScreenPos(ImVec2(canvasPos.x + Spark::Ui::Px(5.0f),
                                         canvasPos.y + canvasSize.y - ImGui::GetTextLineHeightWithSpacing()));
        Spark::Ui::SecondaryText("Nodes: %zu | Connections: %zu | Right-click to add nodes", m_nodes.size(),
                                 m_connections.size());
    }

    void VisualScriptPanel::RenderNode(int nodeIndex)
    {
        auto& nodeUI = m_nodes[nodeIndex];
        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // Each InvisibleButton moves ImGui's cursor. All nodes and wires share one fixed origin.
        float nx = m_canvasOriginX + (nodeUI.posX + m_canvasOffsetX) * m_canvasZoom;
        float ny = m_canvasOriginY + (nodeUI.posY + m_canvasOffsetY) * m_canvasZoom;
        float nw = nodeUI.width * m_canvasZoom;
        float nh = nodeUI.height * m_canvasZoom;

        const ImU32 categoryColor = GetNodeColor(nodeUI.node.type);
        const ImU32 headerColor = Spark::Ui::Col(Spark::Ui::Role::SurfaceRaised);
        const ImU32 bodyColor = Spark::Ui::Col(Spark::Ui::Role::SurfaceOverlay, 0.9f);

        // Node body
        drawList->AddRectFilled(ImVec2(nx, ny), ImVec2(nx + nw, ny + nh), bodyColor, 4.0f);

        // Header: a neutral bar keeps the title legible on every category; the category hue is the
        // band along its top edge.
        drawList->AddRectFilled(ImVec2(nx, ny), ImVec2(nx + nw, ny + 24.0f * m_canvasZoom), headerColor, 4.0f,
                                ImDrawFlags_RoundCornersTop);
        drawList->AddRectFilled(ImVec2(nx, ny), ImVec2(nx + nw, ny + 4.0f * m_canvasZoom), categoryColor, 4.0f,
                                ImDrawFlags_RoundCornersTop);

        // Border: the selected node gets the accent and a thicker outline, so selection is not colour-only.
        const ImU32 borderColor = nodeUI.selected ? Spark::Ui::Col(Spark::Ui::Role::AccentFill)
                                                  : Spark::Ui::Col(Spark::Ui::Role::BorderSubtle);
        drawList->AddRect(ImVec2(nx, ny), ImVec2(nx + nw, ny + nh), borderColor, 4.0f, 0,
                          nodeUI.selected ? 3.0f : 1.5f);

        // Title
        const char* title = GetNodeTitle(nodeUI.node.type);
        const float textSize = ImGui::GetFontSize() * std::min(1.0f, m_canvasZoom);
        drawList->AddText(ImGui::GetFont(), textSize, ImVec2(nx + 8, ny + 5.0f * m_canvasZoom),
                          Spark::Ui::Col(Spark::Ui::Role::TextPrimary), title);

        if (nodeUI.node.type == ScriptNodeType::OnKeyPress)
        {
            const auto key = nodeUI.node.properties.find("key");
            drawList->AddText(ImGui::GetFont(), textSize, ImVec2(nx + 8, ny + 30.0f * m_canvasZoom),
                              Spark::Ui::Col(Spark::Ui::Role::TextPrimary),
                              key == nodeUI.node.properties.end() ? "Space" : key->second.c_str());
        }

        // Comment nodes: render text body
        if (nodeUI.node.type == ScriptNodeType::Comment)
        {
            auto it = nodeUI.node.properties.find("text");
            const char* commentText = (it != nodeUI.node.properties.end()) ? it->second.c_str() : "Comment";
            drawList->AddText(ImVec2(nx + 8, ny + 26.0f * m_canvasZoom), Spark::Ui::Col(Spark::Ui::Role::TextSecondary),
                              commentText);
        }

        // Input pins (with click detection for connection dragging)
        float pinRadius = 5.0f * m_canvasZoom;
        float pinY = ny + 30.0f * m_canvasZoom;
        ImGuiIO& pinIO = ImGui::GetIO();
        for (size_t p = 0; p < nodeUI.node.inputs.size(); ++p)
        {
            ImVec2 pinPos(nx, pinY);
            ImU32 pinColor = GetPinColor(nodeUI.node.inputs[p].kind);
            drawList->AddCircleFilled(pinPos, pinRadius, pinColor);

            // Pin label
            const char* label = GetPinLabel(nodeUI.node.inputs[p].kind, static_cast<int>(p), false, nodeUI.node.type);
            if (label[0] != '\0' && m_canvasZoom > 0.5f)
            {
                drawList->AddText(ImGui::GetFont(), textSize,
                                  ImVec2(pinPos.x + pinRadius + 3.0f, pinPos.y - 6.0f * m_canvasZoom),
                                  Spark::Ui::Col(Spark::Ui::Role::TextSecondary), label);
            }

            // Hover highlight
            float dx = pinIO.MousePos.x - pinPos.x;
            float dy = pinIO.MousePos.y - pinPos.y;
            if (ImGui::IsWindowHovered() && dx * dx + dy * dy < (pinRadius + 4.0f) * (pinRadius + 4.0f))
            {
                drawList->AddCircle(pinPos, pinRadius + 3.0f, Spark::Ui::Col(Spark::Ui::Role::TextPrimary, .78f), 12,
                                    2.0f);
                if (ImGui::IsMouseClicked(0))
                {
                    if (m_isDrawingConnection)
                    {
                        TryCompleteConnection(nodeIndex, static_cast<int>(p), false);
                    }
                    else
                    {
                        TryStartConnection(nodeIndex, static_cast<int>(p), false);
                    }
                }
            }
            pinY += 18.0f * m_canvasZoom;
        }

        // Output pins (with click detection for connection dragging)
        pinY = ny + 30.0f * m_canvasZoom;
        for (size_t p = 0; p < nodeUI.node.outputs.size(); ++p)
        {
            ImVec2 pinPos(nx + nw, pinY);
            ImU32 pinColor = GetPinColor(nodeUI.node.outputs[p].kind);
            drawList->AddCircleFilled(pinPos, pinRadius, pinColor);

            // Pin label (right-aligned)
            const char* outLabel =
                GetPinLabel(nodeUI.node.outputs[p].kind, static_cast<int>(p), true, nodeUI.node.type);
            if (outLabel[0] != '\0' && m_canvasZoom > 0.5f)
            {
                float textWidth = ImGui::CalcTextSize(outLabel).x * std::min(1.0f, m_canvasZoom);
                drawList->AddText(ImGui::GetFont(), textSize,
                                  ImVec2(pinPos.x - pinRadius - 3.0f - textWidth, pinPos.y - 6.0f * m_canvasZoom),
                                  Spark::Ui::Col(Spark::Ui::Role::TextSecondary), outLabel);
            }

            float dx = pinIO.MousePos.x - pinPos.x;
            float dy = pinIO.MousePos.y - pinPos.y;
            if (ImGui::IsWindowHovered() && dx * dx + dy * dy < (pinRadius + 4.0f) * (pinRadius + 4.0f))
            {
                drawList->AddCircle(pinPos, pinRadius + 3.0f, Spark::Ui::Col(Spark::Ui::Role::TextPrimary, .78f), 12,
                                    2.0f);
                if (ImGui::IsMouseClicked(0))
                {
                    if (m_isDrawingConnection)
                    {
                        TryCompleteConnection(nodeIndex, static_cast<int>(p), true);
                    }
                    else
                    {
                        TryStartConnection(nodeIndex, static_cast<int>(p), true);
                    }
                }
            }
            pinY += 18.0f * m_canvasZoom;
        }

        // Node interaction (selection, dragging)
        ImGui::SetCursorScreenPos(ImVec2(nx, ny));
        ImGui::InvisibleButton(("node_" + std::to_string(nodeIndex)).c_str(), ImVec2(nw, nh));

        if (ImGui::IsItemClicked(0))
        {
            // Deselect others
            for (auto& n : m_nodes)
            {
                n.selected = false;
            }
            nodeUI.selected = true;
            m_selectedNode = nodeIndex;
        }

        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
        {
            ImVec2 delta = ImGui::GetIO().MouseDelta;
            nodeUI.posX += delta.x / m_canvasZoom;
            nodeUI.posY += delta.y / m_canvasZoom;
            if (delta.x != 0 || delta.y != 0)
            {
                MarkEdited();
            }
        }

        // Delete belongs to the focused canvas. Text editing in Properties must never delete a node.
        if (nodeUI.selected && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput &&
            ImGui::IsKeyPressed(ImGuiKey_Delete))
        {
            RemoveNodeDirect(nodeIndex);
        }
    }

    void VisualScriptPanel::RenderConnections()
    {
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImVec2 canvasPos = ImGui::GetCursorScreenPos();

        for (const auto& connUI : m_connections)
        {
            const auto& conn = connUI.connection;

            // Find source and target nodes
            const NodeUI* fromNode = nullptr;
            const NodeUI* toNode = nullptr;
            for (const auto& n : m_nodes)
            {
                if (n.node.id == conn.fromNode)
                {
                    fromNode = &n;
                }
                if (n.node.id == conn.toNode)
                {
                    toNode = &n;
                }
            }
            if (!fromNode || !toNode)
            {
                continue;
            }

            // Calculate pin positions
            float fromX = canvasPos.x + (fromNode->posX + fromNode->width + m_canvasOffsetX) * m_canvasZoom;
            float fromY =
                canvasPos.y + (fromNode->posY + 30.0f + conn.fromPin * 18.0f + m_canvasOffsetY) * m_canvasZoom;
            float toX = canvasPos.x + (toNode->posX + m_canvasOffsetX) * m_canvasZoom;
            float toY = canvasPos.y + (toNode->posY + 30.0f + conn.toPin * 18.0f + m_canvasOffsetY) * m_canvasZoom;

            // Determine wire color from source pin
            ImU32 wireColor = Spark::Ui::Col(Spark::Ui::Role::TextSecondary, 0.78f);
            if (conn.fromPin < fromNode->node.outputs.size())
            {
                wireColor = GetPinColor(fromNode->node.outputs[conn.fromPin].kind);
            }

            // Draw bezier curve
            float dx = std::abs(toX - fromX) * 0.5f;
            drawList->AddBezierCubic(ImVec2(fromX, fromY), ImVec2(fromX + dx, fromY), ImVec2(toX - dx, toY),
                                     ImVec2(toX, toY), wireColor, 2.0f * m_canvasZoom);
        }
    }

    void VisualScriptPanel::HandleCanvasInput()
    {
        ImGuiIO& io = ImGui::GetIO();

        // Pan with middle mouse button
        if (ImGui::IsMouseDragging(2))
        {
            m_canvasOffsetX += io.MouseDelta.x / m_canvasZoom;
            m_canvasOffsetY += io.MouseDelta.y / m_canvasZoom;
        }

        // Zoom with scroll wheel
        if (std::abs(io.MouseWheel) > 0.0f)
        {
            m_canvasZoom *= (io.MouseWheel > 0) ? 1.1f : 0.9f;
            m_canvasZoom = std::clamp(m_canvasZoom, 0.25f, 3.0f);
        }

        // Right-click context menu
        if (ImGui::IsMouseClicked(1))
        {
            m_showContextMenu = true;
            m_contextMenuX = (io.MousePos.x - m_canvasOriginX) / m_canvasZoom - m_canvasOffsetX;
            m_contextMenuY = (io.MousePos.y - m_canvasOriginY) / m_canvasZoom - m_canvasOffsetY;
        }

        // Cancel connection drawing on right-click or Escape
        if (m_isDrawingConnection)
        {
            if (ImGui::IsMouseClicked(1) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_isDrawingConnection = false;
                m_connectionSourceNode = -1;
            }
        }

        // Click on empty space deselects
        int pinIndex = -1;
        bool isOutput = false;
        if (ImGui::IsMouseClicked(0) && HitTestPin(io.MousePos.x, io.MousePos.y, pinIndex, isOutput) < 0)
        {
            if (m_isDrawingConnection)
            {
                m_isDrawingConnection = false;
                m_connectionSourceNode = -1;
            }
            for (auto& n : m_nodes)
            {
                n.selected = false;
            }
            m_selectedNode = -1;
        }
    }

    void VisualScriptPanel::AddContextMenuNode()
    {
        static const auto categories = BuildPaletteCategories();
        for (const auto& category : categories)
        {
            if (ImGui::BeginMenu(category.name.c_str()))
            {
                for (const auto* entry : category.entries)
                {
                    if (ImGui::MenuItem(entry->displayName))
                    {
                        AddNodeAtPosition(entry->type, m_contextMenuX, m_contextMenuY);
                    }
                }
                ImGui::EndMenu();
            }
        }
    }

    void VisualScriptPanel::AddNodeAtPosition(ScriptNodeType type, float x, float y)
    {
        if (m_nextNodeId > VisualScriptGraphIO::kMaxNodeId)
        {
            // Ids never wrap: a reused id would make the graph unsavable and drop a node at compile time.
            ShowError("Cannot add node. The maximum node ID has been reached.");
            return;
        }

        m_nodes.push_back(MakeNodeUI(MakeVisualScriptNode(type, m_nextNodeId++, x, y)));
        MarkEdited();
    }

    // ========================================================================
    // Variables Panel
    // ========================================================================

    void VisualScriptPanel::RenderVariablesPanel()
    {
        ImGui::Text("Variables");
        ImGui::Separator();

        for (int i = 0; i < static_cast<int>(m_variables.size()); ++i)
        {
            ImGui::PushID(i);
            auto& var = m_variables[i];

            ImGui::SetNextItemWidth(Spark::Ui::Px(80.0f));
            if (ImGui::InputText("##name", var.name, sizeof(var.name)))
            {
                MarkEdited();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(Spark::Ui::Px(60.0f));
            if (ImGui::Combo("##type", &var.typeIndex, kVariableKindNames,
                             static_cast<int>(std::size(kVariableKindNames))))
            {
                MarkEdited();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("X"))
            {
                m_variables.erase(m_variables.begin() + i);
                MarkEdited();
                ImGui::PopID();
                break;
            }

            if (ImGui::InputText("Initial value", var.defaultValue, sizeof(var.defaultValue)))
            {
                MarkEdited();
            }
            ImGui::PopID();
        }

        if (ImGui::SmallButton("+ Variable"))
        {
            // First free varN: a count-based name would repeat after a delete, and the loader rejects duplicates.
            VariableUI var{};
            for (size_t suffix = m_variables.size();; ++suffix)
            {
                std::snprintf(var.name, sizeof(var.name), "var%zu", suffix);
                const bool taken =
                    std::any_of(m_variables.begin(), m_variables.end(), [&var](const VariableUI& existing)
                                { return std::strcmp(existing.name, var.name) == 0; });
                if (!taken)
                {
                    break;
                }
            }
            m_variables.push_back(var);
            MarkEdited();
        }
    }

    // ========================================================================
    // Node Properties
    // ========================================================================

    void VisualScriptPanel::RenderNodeProperties()
    {
        Spark::Ui::SubHeader("Properties");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##chooseNode", "Select a node..."))
        {
            for (int i = 0; i < static_cast<int>(m_nodes.size()); ++i)
            {
                const auto& node = m_nodes[i].node;
                const auto label = std::to_string(node.id) + "  " + GetNodeTitle(node.type);
                if (ImGui::Selectable(label.c_str(), i == m_selectedNode))
                {
                    for (auto& item : m_nodes)
                    {
                        item.selected = false;
                    }
                    m_nodes[i].selected = true;
                    m_selectedNode = i;
                }
            }
            ImGui::EndCombo();
        }

        if (m_selectedNode < 0 || m_selectedNode >= static_cast<int>(m_nodes.size()))
        {
            Spark::Ui::EmptyState(ICON_FA_PROJECT_DIAGRAM, "No node selected", "Select a node on the canvas");
            return;
        }

        auto& nodeUI = m_nodes[m_selectedNode];
        Spark::Ui::KeyValue("Type", "%s", GetNodeTitle(nodeUI.node.type));
        ImGui::Text("ID: %u", nodeUI.node.id);
        ImGui::PushID(static_cast<int>(nodeUI.node.id));

        // Edit default values for input pins
        for (size_t i = 0; i < nodeUI.node.inputs.size(); ++i)
        {
            auto& pin = nodeUI.node.inputs[i];
            ImGui::PushID(static_cast<int>(i));

            const auto wire =
                std::find_if(m_connections.begin(), m_connections.end(), [&](const auto& c)
                             { return c.connection.toNode == nodeUI.node.id && c.connection.toPin == i; });
            if (wire != m_connections.end())
            {
                Spark::Ui::SecondaryText("Input %zu from #%u", i + 1, wire->connection.fromNode);
                if (ImGui::SmallButton("Disconnect"))
                {
                    m_connections.erase(wire);
                    MarkEdited();
                }
                ImGui::PopID();
                continue;
            }

            if (pin.kind != PinKind::Execution)
            {
                ImGui::Text("Input %zu (%s)", i + 1, VisualScriptGraphIO::PinKindName(pin.kind));
            }
            switch (pin.kind)
            {
            case PinKind::Float:
                if (ImGui::DragFloat("##val", &pin.defaultValue[0], 0.1f))
                {
                    MarkEdited();
                }
                break;
            case PinKind::Vector3:
                if (ImGui::DragFloat3("##val", pin.defaultValue, 0.1f))
                {
                    MarkEdited();
                }
                break;
            case PinKind::Int:
            {
                // The .vscript format stores Int defaults in a float, exact only within +-2^24.
                constexpr int kIntDefaultLimit = 1 << 24;
                int val = static_cast<int>(pin.defaultValue[0]);
                if (ImGui::DragInt("##val", &val, 1.0f, -kIntDefaultLimit, kIntDefaultLimit, "%d",
                                   ImGuiSliderFlags_AlwaysClamp))
                {
                    pin.defaultValue[0] = static_cast<float>(val);
                    MarkEdited();
                }
                break;
            }
            case PinKind::Bool:
            {
                bool val = pin.defaultValue[0] != 0.0f;
                if (ImGui::Checkbox("##val", &val))
                {
                    pin.defaultValue[0] = val ? 1.0f : 0.0f;
                    MarkEdited();
                }
                break;
            }
            case PinKind::String:
            {
                // Keep long, loaded text intact when editing a value beyond the old 127-byte limit.
                std::vector<char> text(std::max<size_t>(512, pin.defaultString.size() + 256));
                std::copy(pin.defaultString.begin(), pin.defaultString.end(), text.begin());
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputText("##val", text.data(), text.size()))
                {
                    pin.defaultString = text.data();
                    MarkEdited();
                }
                break;
            }
            default:
                break;
            }

            ImGui::PopID();
        }

        // Node-specific properties
        auto& props = nodeUI.node.properties;

        // Key name dropdown for input nodes
        if (nodeUI.node.type == ScriptNodeType::OnKeyPress || nodeUI.node.type == ScriptNodeType::GetKeyDown ||
            nodeUI.node.type == ScriptNodeType::GetKey)
        {
            // ScriptKeyNameToVK supports keyboard inputs on both Windows and the SDL host.
            static constexpr const char* keys[] = {
                "Space",      "Enter",    "Escape",    "Tab",     "Up",       "Down", "Left", "Right", "LeftShift",
                "RightShift", "LeftCtrl", "RightCtrl", "LeftAlt", "RightAlt", "A",    "B",    "C",     "D",
                "E",          "F",        "G",         "H",       "I",        "J",    "K",    "L",     "M",
                "N",          "O",        "P",         "Q",       "R",        "S",    "T",    "U",     "V",
                "W",          "X",        "Y",         "Z",       "0",        "1",    "2",    "3",     "4",
                "5",          "6",        "7",         "8",       "9"};
            const auto it = props.find("key");
            const auto current = (it != props.end()) ? it->second : "Space";
            if (ImGui::BeginCombo("Key", current.c_str()))
            {
                for (const auto* key : keys)
                {
                    if (ImGui::Selectable(key, current == key))
                    {
                        props["key"] = key;
                        MarkEdited();
                    }
                    if (current == key)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        }

        const auto editProperty = [&](const char* name, const char* label, const char* fallback = "")
        {
            const auto found = props.find(name);
            const std::string_view value =
                found == props.end() ? std::string_view(fallback) : std::string_view(found->second);
            std::vector<char> text(std::max<size_t>(512, value.size() + 256));
            std::copy(value.begin(), value.end(), text.begin());
            const bool edited = nodeUI.node.type == ScriptNodeType::Comment
                                    ? ImGui::InputTextMultiline(label, text.data(), text.size(), Spark::Ui::Px2(0, 60))
                                    : ImGui::InputText(label, text.data(), text.size());
            if (edited)
            {
                props[name] = text.data();
                MarkEdited();
            }
        };
        switch (nodeUI.node.type)
        {
        case ScriptNodeType::PlaySound:
            editProperty("sound", "Sound");
            break;
        case ScriptNodeType::PlayAnimation:
            editProperty("animation", "Animation");
            break;
        case ScriptNodeType::FireEvent:
            editProperty("event", "Event");
            break;
        case ScriptNodeType::SpawnEntity:
        case ScriptNodeType::GetEntityByName:
            editProperty("name", "Entity name", "Entity");
            break;
        case ScriptNodeType::CallFunction:
            editProperty("function", "Function", "myFunction");
            break;
        case ScriptNodeType::GetVariable:
        case ScriptNodeType::SetVariable:
        {
            editProperty("name", "Variable", "var");
            const auto it = props.find("name");
            if (!m_variables.empty() &&
                ImGui::BeginCombo("##varlist", it != props.end() ? it->second.c_str() : "Select..."))
            {
                for (const auto& v : m_variables)
                {
                    if (ImGui::Selectable(v.name))
                    {
                        props["name"] = v.name;
                        MarkEdited();
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case ScriptNodeType::Comment:
            editProperty("text", "##comment", "Comment");
            break;
        default:
            break;
        }
        ImGui::PopID();
    }

    // ========================================================================
    // Compile Bar
    // ========================================================================

    void VisualScriptPanel::RenderCompileBar()
    {
        RenderGraphPicker();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Spark::Ui::Px(180.0f));
        if (ImGui::InputText("Script name", m_scriptName, sizeof(m_scriptName)))
        {
            MarkEdited();
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Use VS_ followed by letters, digits or underscores. A new name saves a copy.");
        }
        if (IsModified())
        {
            ImGui::SameLine();
            Spark::Ui::SecondaryText("Unsaved");
        }

        if (ImGui::Button("Save graph"))
        {
            SaveGraph(false);
        }
        ImGui::SameLine();
        if (ImGui::Button("Compile"))
        {
            SaveGraph(true);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(
                "Generate AngelScript in Assets/Scripts. The game checks and runs the code at play time.");
        }
        ImGui::SameLine();
        if (ImGui::Button("Compile & Attach"))
        {
            SaveGraph(true, true);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Save both files and attach to the selected object. Run with F5 in a trusted project.");
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Debug", &m_debugCompile))
        {
            m_message.clear();
            m_lastCompiledSource.clear();
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Insert trace calls for each node (view in Script Debugger panel)");
        }
        ImGui::SameLine();
        if (ImGui::Button("Fit"))
        {
            m_fitCanvas = true;
        }

        if (!m_message.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            Spark::Ui::StatusText(m_failed ? Spark::Ui::Status::Error : Spark::Ui::Status::Success, "%s",
                                  m_message.c_str());
            ImGui::PopTextWrapPos();
        }
        else if (m_nodes.empty())
        {
            ImGui::TextWrapped("Choose New for a starter graph, or add an event from the palette.");
        }
        if (!m_description.empty())
        {
            ImGui::TextWrapped("%s", m_description.c_str());
        }

        // Generated code preview (collapsible)
        if (!m_lastCompiledSource.empty())
        {
            if (Spark::Ui::SectionHeader("Generated AngelScript", nullptr, false))
            {
                ImGui::BeginChild("CodePreview", Spark::Ui::Px2(0, 200), true);
                {
                    Spark::Ui::ScopedFont mono(Spark::Ui::FontRole::Mono);
                    ImGui::TextUnformatted(m_lastCompiledSource.c_str());
                }
                ImGui::EndChild();
            }
        }
    }

    // ========================================================================
    // Compilation
    // ========================================================================

    Spark::Scripting::VisualScriptGraph VisualScriptPanel::BuildGraph() const
    {
        VisualScriptGraph graph;
        graph.className = m_scriptName;
        graph.description = m_description;
        for (const auto& nodeUI : m_nodes)
        {
            graph.nodes.push_back(nodeUI.node);
            graph.nodes.back().editorX = nodeUI.posX;
            graph.nodes.back().editorY = nodeUI.posY;
        }
        for (const auto& connUI : m_connections)
        {
            graph.connections.push_back(connUI.connection);
        }
        for (const auto& varUI : m_variables)
        {
            VariableDecl var;
            var.name = varUI.name;
            var.type = kVariableKinds[std::clamp(varUI.typeIndex, 0, static_cast<int>(std::size(kVariableKinds)) - 1)];
            var.defaultValue = varUI.defaultValue;
            graph.variables.push_back(std::move(var));
        }
        graph.functions = m_functions;
        graph.customEvents = m_customEvents;
        return graph;
    }

    void VisualScriptPanel::ResetForProject()
    {
        m_openName[0] = '\0';
        m_importGenerated = m_loading = false;
        m_starterIndex = 0;
        ApplyGraph(m_document.NewGraph(VisualScriptStarter::Blank), false);
    }

    void VisualScriptPanel::RenderGraphPicker()
    {
        if (ImGui::Button("New..."))
        {
            m_loading = false;
            ImGui::OpenPopup("Choose graph");
        }
        ImGui::SameLine();
        if (ImGui::Button("Load..."))
        {
            m_loading = true;
            m_importGenerated = false;
            std::snprintf(m_openName, sizeof(m_openName), "%s", m_scriptName);
            ImGui::OpenPopup("Choose graph");
        }
        if (!ImGui::BeginPopupModal("Choose graph", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            return;
        }

        if (m_loading)
        {
            if (ImGui::Checkbox("Import a copy from Generated", &m_importGenerated) &&
                std::strcmp(m_openName, m_importGenerated ? "VS_MyScript" : "MyScript") == 0)
            {
                std::snprintf(m_openName, sizeof(m_openName), "%s", m_importGenerated ? "MyScript" : "VS_MyScript");
            }
            ImGui::TextUnformatted(m_importGenerated ? "Load from Assets/Scripts/Generated (omit .vscript)"
                                                     : "Load from Assets/Scripts (omit .vscript)");
            ImGui::InputText("Name", m_openName, sizeof(m_openName));
        }
        else
        {
            ImGui::TextUnformatted("Choose an editable starting point");
            ImGui::RadioButton("Blank graph", &m_starterIndex, static_cast<int>(VisualScriptStarter::Blank));
            ImGui::RadioButton("On start - print a welcome message", &m_starterIndex,
                               static_cast<int>(VisualScriptStarter::StartMessage));
            ImGui::RadioButton("Press D - move this object one step", &m_starterIndex,
                               static_cast<int>(VisualScriptStarter::MoveOnKey));
            ImGui::RadioButton("Press E - add 10 points and print the score", &m_starterIndex,
                               static_cast<int>(VisualScriptStarter::ScoreOnKey));
        }

        ImGui::Separator();
        if (IsModified())
        {
            ImGui::TextUnformatted("This will discard unsaved edits. Cancel to save them first.");
        }
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(IsModified() ? "Discard edits and continue" : (m_loading ? "Load" : "Create")))
        {
            if (m_loading)
            {
                const auto root = Spark::FileUtils::PathFromUtf8(ProjectManager::GetActiveProjectPath());
                if (auto graph = m_document.Load(root, m_openName, m_importGenerated))
                {
                    ApplyGraph(std::move(*graph), m_importGenerated);
                    if (m_importGenerated)
                    {
                        m_message = "Imported an unsaved copy. Check the script name before saving.";
                    }
                }
                else
                {
                    ShowError("Could not load graph. " + graph.error());
                }
            }
            else
            {
                const auto starter = static_cast<VisualScriptStarter>(m_starterIndex);
                ApplyGraph(m_document.NewGraph(starter), starter != VisualScriptStarter::Blank);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void VisualScriptPanel::ShowError(std::string message)
    {
        m_failed = true;
        m_message = std::move(message);
        m_lastCompiledSource.clear();
    }

    void VisualScriptPanel::MarkEdited()
    {
        if (m_graphProject.empty())
        {
            m_graphProject = ProjectManager::GetActiveProjectPath();
        }
        SetModified(true);
        m_message.clear();
        m_lastCompiledSource.clear();
    }

    void VisualScriptPanel::SaveGraph(bool generate, bool attach)
    {
        const auto project = ProjectManager::GetActiveProjectPath();
        if (!m_graphProject.empty() && project != m_graphProject)
        {
            ShowError("The active project changed. Reopen the original project to save this graph.");
            return;
        }

        const auto graph = BuildGraph();
        auto result = m_document.Save(Spark::FileUtils::PathFromUtf8(project), graph, generate, m_debugCompile);
        if (!result)
        {
            ShowError(result.error());
            return;
        }

        SetModified(false);
        m_graphProject = project;
        m_lastCompiledSource = std::move(*result);
        m_failed = false;
        const auto path = VisualScriptDocument::ScriptPath(graph.className);
        m_message = generate ? "Saved graph and generated " + path + "."
                             : "Saved Assets/Scripts/" + graph.className + ".vscript. Compile to update the script.";
        if (!attach)
        {
            return;
        }

        // A command can rewire the panel and replace its handler while it runs.
        const auto handler = m_attachHandler;
        std::string error;
        if (!handler || !handler(graph.className, path, error))
        {
            m_failed = true;
            m_message += " Could not attach. " + (error.empty() ? "Select a scene object and retry." : error);
            return;
        }
        m_message = "Attached " + path + ". Use F5 in a trusted project to run it.";
    }

    VisualScriptPanel::NodeUI VisualScriptPanel::MakeNodeUI(ScriptNode node)
    {
        NodeUI ui;
        ui.posX = node.editorX;
        ui.posY = node.editorY;
        const auto pins = std::max(node.inputs.size(), node.outputs.size());
        ui.height = std::max(50.0f, 40.0f + static_cast<float>(pins) * 18.0f);
        if (node.type == ScriptNodeType::Comment)
        {
            ui.width = 200.0f;
            ui.height = 60.0f;
        }
        ui.node = std::move(node);
        return ui;
    }

    void VisualScriptPanel::ApplyGraph(VisualScriptGraph graph, bool modified)
    {
        m_nodes.clear();
        m_connections.clear();
        m_variables.clear();
        m_selectedNode = -1;
        m_isDrawingConnection = false;
        m_connectionSourceNode = -1;
        m_showContextMenu = false;
        m_fitCanvas = true;
        m_nextNodeId = 1;
        m_failed = false;
        m_message.clear();
        m_lastCompiledSource.clear();
        m_graphProject = ProjectManager::GetActiveProjectPath();
        SetModified(modified);

        for (auto& node : graph.nodes)
        {
            m_nextNodeId = std::max(m_nextNodeId, node.id + 1);
            m_nodes.push_back(MakeNodeUI(std::move(node)));
        }
        for (const auto& connection : graph.connections)
        {
            m_connections.push_back(ConnectionUI{connection});
        }
        for (const auto& var : graph.variables)
        {
            VariableUI varUI{};
            std::snprintf(varUI.name, sizeof(varUI.name), "%s", var.name.c_str());
            const auto* kind = std::find(std::begin(kVariableKinds), std::end(kVariableKinds), var.type);
            varUI.typeIndex = static_cast<int>(kind - std::begin(kVariableKinds));
            std::snprintf(varUI.defaultValue, sizeof(varUI.defaultValue), "%s", var.defaultValue.c_str());
            m_variables.push_back(varUI);
        }
        std::snprintf(m_scriptName, sizeof(m_scriptName), "%s", graph.className.c_str());
        m_description = std::move(graph.description);
        m_functions = std::move(graph.functions);
        m_customEvents = std::move(graph.customEvents);
    }

    // ========================================================================
    // Connection Management
    // ========================================================================

    void VisualScriptPanel::TryStartConnection(int nodeIndex, int pinIndex, bool isOutput)
    {
        m_isDrawingConnection = true;
        m_connectionSourceNode = nodeIndex;
        m_connectionSourcePin = pinIndex;
        m_connectionSourceIsOutput = isOutput;
    }

    void VisualScriptPanel::TryCompleteConnection(int nodeIndex, int pinIndex, bool isOutput)
    {
        if (!m_isDrawingConnection || m_connectionSourceNode < 0)
        {
            m_isDrawingConnection = false;
            return;
        }

        // Must connect output → input (or input → output)
        if (m_connectionSourceIsOutput == isOutput)
        {
            m_isDrawingConnection = false;
            m_connectionSourceNode = -1;
            return;
        }

        // No self-connections
        if (m_connectionSourceNode == nodeIndex)
        {
            m_isDrawingConnection = false;
            m_connectionSourceNode = -1;
            return;
        }

        // Determine which is output and which is input
        int outNode = m_connectionSourceIsOutput ? m_connectionSourceNode : nodeIndex;
        int outPin = m_connectionSourceIsOutput ? m_connectionSourcePin : pinIndex;
        int inNode = m_connectionSourceIsOutput ? nodeIndex : m_connectionSourceNode;
        int inPin = m_connectionSourceIsOutput ? pinIndex : m_connectionSourcePin;

        // Type compatibility check
        if (outNode >= 0 && outNode < static_cast<int>(m_nodes.size()) && inNode >= 0 &&
            inNode < static_cast<int>(m_nodes.size()))
        {
            const auto& srcNode = m_nodes[outNode];
            const auto& dstNode = m_nodes[inNode];

            if (outPin < static_cast<int>(srcNode.node.outputs.size()) &&
                inPin < static_cast<int>(dstNode.node.inputs.size()))
            {
                PinKind srcKind = srcNode.node.outputs[outPin].kind;
                PinKind dstKind = dstNode.node.inputs[inPin].kind;

                if (AreTypesCompatible(srcKind, dstKind))
                {
                    // Check for duplicate connections
                    uint32_t fromId = srcNode.node.id;
                    uint32_t toId = dstNode.node.id;
                    bool duplicate = false;
                    for (const auto& c : m_connections)
                    {
                        if (c.connection.fromNode == fromId && c.connection.fromPin == static_cast<uint32_t>(outPin) &&
                            c.connection.toNode == toId && c.connection.toPin == static_cast<uint32_t>(inPin))
                        {
                            duplicate = true;
                            break;
                        }
                    }

                    if (!duplicate)
                    {
                        // One wire per input, and one wire out of an execution output: the same rules the
                        // .vscript loader enforces, so every graph the panel builds can be saved.
                        const bool execOutput = srcKind == PinKind::Execution;
                        std::erase_if(m_connections,
                                      [fromId, outPin, toId, inPin, execOutput](const ConnectionUI& c)
                                      {
                                          const bool sameInput = c.connection.toNode == toId &&
                                                                 c.connection.toPin == static_cast<uint32_t>(inPin);
                                          const bool sameExecOutput =
                                              execOutput && c.connection.fromNode == fromId &&
                                              c.connection.fromPin == static_cast<uint32_t>(outPin);
                                          return sameInput || sameExecOutput;
                                      });

                        ConnectionUI conn;
                        conn.connection.fromNode = fromId;
                        conn.connection.fromPin = static_cast<uint32_t>(outPin);
                        conn.connection.toNode = toId;
                        conn.connection.toPin = static_cast<uint32_t>(inPin);
                        m_connections.push_back(conn);
                        MarkEdited();
                    }
                }
            }
        }

        m_isDrawingConnection = false;
        m_connectionSourceNode = -1;
    }

    bool VisualScriptPanel::AreTypesCompatible(PinKind a, PinKind b) const
    {
        // Same rule the .vscript loader enforces, in either wiring direction.
        return VisualScriptGraphIO::ArePinKindsCompatible(a, b) || VisualScriptGraphIO::ArePinKindsCompatible(b, a);
    }

    void VisualScriptPanel::GetPinScreenPos(int nodeIndex, int pinIndex, bool isOutput, float& outX, float& outY) const
    {
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(m_nodes.size()))
        {
            outX = 0;
            outY = 0;
            return;
        }

        const auto& n = m_nodes[nodeIndex];
        float nx = m_canvasOriginX + (n.posX + m_canvasOffsetX) * m_canvasZoom;
        float ny = m_canvasOriginY + (n.posY + m_canvasOffsetY) * m_canvasZoom;
        float nw = n.width * m_canvasZoom;
        float pinY = ny + (30.0f + pinIndex * 18.0f) * m_canvasZoom;

        outX = isOutput ? (nx + nw) : nx;
        outY = pinY;
    }

    void VisualScriptPanel::RenderPendingConnection()
    {
        if (!m_isDrawingConnection || m_connectionSourceNode < 0)
        {
            return;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        float startX, startY;
        GetPinScreenPos(m_connectionSourceNode, m_connectionSourcePin, m_connectionSourceIsOutput, startX, startY);
        ImVec2 startPos(startX, startY);
        ImVec2 endPos = ImGui::GetIO().MousePos;

        // Determine wire color from source pin
        ImU32 wireColor = Spark::Ui::Col(Spark::Ui::Role::TextSecondary, 0.6f);
        if (m_connectionSourceNode < static_cast<int>(m_nodes.size()))
        {
            const auto& srcNode = m_nodes[m_connectionSourceNode];
            if (m_connectionSourceIsOutput && m_connectionSourcePin < static_cast<int>(srcNode.node.outputs.size()))
            {
                wireColor = GetPinColor(srcNode.node.outputs[m_connectionSourcePin].kind);
            }
            else if (!m_connectionSourceIsOutput &&
                     m_connectionSourcePin < static_cast<int>(srcNode.node.inputs.size()))
            {
                wireColor = GetPinColor(srcNode.node.inputs[m_connectionSourcePin].kind);
            }
        }

        float dx = std::abs(endPos.x - startPos.x) * 0.5f;
        if (m_connectionSourceIsOutput)
        {
            drawList->AddBezierCubic(startPos, ImVec2(startPos.x + dx, startPos.y), ImVec2(endPos.x - dx, endPos.y),
                                     endPos, wireColor, 2.0f);
        }
        else
        {
            drawList->AddBezierCubic(startPos, ImVec2(startPos.x - dx, startPos.y), ImVec2(endPos.x + dx, endPos.y),
                                     endPos, wireColor, 2.0f);
        }
    }

    int VisualScriptPanel::HitTestPin(float mouseX, float mouseY, int& outPinIndex, bool& outIsOutput) const
    {
        float hitRadius = 5.0f * m_canvasZoom + 4.0f;

        for (int i = 0; i < static_cast<int>(m_nodes.size()); i++)
        {
            // Check output pins
            for (int p = 0; p < static_cast<int>(m_nodes[i].node.outputs.size()); p++)
            {
                float px, py;
                GetPinScreenPos(i, p, true, px, py);
                float dx = mouseX - px;
                float dy = mouseY - py;
                if (dx * dx + dy * dy < hitRadius * hitRadius)
                {
                    outPinIndex = p;
                    outIsOutput = true;
                    return i;
                }
            }
            // Check input pins
            for (int p = 0; p < static_cast<int>(m_nodes[i].node.inputs.size()); p++)
            {
                float px, py;
                GetPinScreenPos(i, p, false, px, py);
                float dx = mouseX - px;
                float dy = mouseY - py;
                if (dx * dx + dy * dy < hitRadius * hitRadius)
                {
                    outPinIndex = p;
                    outIsOutput = false;
                    return i;
                }
            }
        }
        return -1;
    }

    // ========================================================================
    // Undo/Redo Command Implementations
    // ========================================================================

    void AddNodeCommand::Execute()
    {
        m_panel->AddNodeAtPositionDirect(m_type, m_x, m_y);
        if (!m_panel->GetNodes().empty())
        {
            m_createdNodeId = m_panel->GetNodes().back().node.id;
        }
    }

    void AddNodeCommand::Undo()
    {
        auto& nodes = m_panel->GetNodes();
        for (size_t i = 0; i < nodes.size(); i++)
        {
            if (nodes[i].node.id == m_createdNodeId)
            {
                m_panel->RemoveNodeDirect(static_cast<int>(i));
                break;
            }
        }
    }

    void RemoveNodeCommand::Execute()
    {
        auto& nodes = m_panel->GetNodes();
        if (m_nodeIndex >= 0 && m_nodeIndex < static_cast<int>(nodes.size()))
        {
            m_savedNode = nodes[m_nodeIndex].node;
            m_savedX = nodes[m_nodeIndex].posX;
            m_savedY = nodes[m_nodeIndex].posY;

            uint32_t nodeId = m_savedNode.id;
            m_savedConnections.clear();
            for (const auto& c : m_panel->GetConnections())
            {
                if (c.connection.fromNode == nodeId || c.connection.toNode == nodeId)
                {
                    m_savedConnections.push_back(c.connection);
                }
            }

            m_panel->RemoveNodeDirect(m_nodeIndex);
        }
    }

    void RemoveNodeCommand::Undo()
    {
        m_panel->AddNodeAtPositionDirect(m_savedNode.type, m_savedX, m_savedY);
        auto& nodes = m_panel->GetNodes();
        if (!nodes.empty())
        {
            nodes.back().node = m_savedNode;
        }

        for (const auto& conn : m_savedConnections)
        {
            m_panel->AddConnectionDirect(conn);
        }
    }

    void AddConnectionCommand::Execute()
    {
        m_panel->AddConnectionDirect(m_conn);
    }

    void AddConnectionCommand::Undo()
    {
        m_panel->RemoveConnectionDirect(m_conn);
    }

    void VisualScriptPanel::AddNodeAtPositionDirect(ScriptNodeType type, float x, float y)
    {
        AddNodeAtPosition(type, x, y);
    }

    void VisualScriptPanel::RemoveNodeDirect(int nodeIndex)
    {
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(m_nodes.size()))
        {
            return;
        }
        uint32_t nodeId = m_nodes[nodeIndex].node.id;
        std::erase_if(m_connections, [nodeId](const ConnectionUI& c)
                      { return c.connection.fromNode == nodeId || c.connection.toNode == nodeId; });
        m_nodes.erase(m_nodes.begin() + nodeIndex);
        if (m_selectedNode == nodeIndex)
        {
            m_selectedNode = -1;
        }
        else if (m_selectedNode > nodeIndex)
        {
            --m_selectedNode;
        }
        m_isDrawingConnection = false;
        m_connectionSourceNode = -1;
        MarkEdited();
    }

    void VisualScriptPanel::AddConnectionDirect(const ScriptConnection& conn)
    {
        ConnectionUI c;
        c.connection = conn;
        m_connections.push_back(c);
        MarkEdited();
    }

    void VisualScriptPanel::RemoveConnectionDirect(const ScriptConnection& conn)
    {
        const auto removed =
            std::erase_if(m_connections,
                          [&conn](const ConnectionUI& c)
                          {
                              return c.connection.fromNode == conn.fromNode && c.connection.fromPin == conn.fromPin &&
                                     c.connection.toNode == conn.toNode && c.connection.toPin == conn.toPin;
                          });
        if (removed)
        {
            MarkEdited();
        }
    }

} // namespace SparkEditor
