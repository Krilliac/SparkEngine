/**
 * @file AssetBrowserGrid.cpp
 * @brief Asset browser toolbar, thumbnails, drag payloads, and details.
 */
#include "AssetBrowserPanel.h"
#include "AssetBrowserPathUtils.h"
#include "AssetBrowserPreview.h"
#include "../AssetPipeline/EditorAssetDrag.h"
#include "../Core/EditorIcons.h"
#include "../Core/EditorFonts.h"
#include "Utils/LogMacros.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <imgui.h>
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include "SparkUI/WorkspaceLayout.h"
namespace SparkEditor
{
    using AssetBrowserDetail::PathFromUtf8;
    using AssetBrowserDetail::PathToUtf8;
    // Helper to get icon for file extension
    static const char* GetFileTypeIcon(const std::string& ext)
    {
        using AssetBrowserDetail::AssetKind;
        switch (AssetBrowserDetail::ClassifyAssetKind(ext))
        {
        case AssetKind::Mesh:
            return ICON_FA_CUBE;
        case AssetKind::Texture:
            return ICON_FA_IMAGE;
        case AssetKind::Audio:
            return ICON_FA_VOLUME_UP;
        case AssetKind::Script:
            return ICON_FA_CODE;
        case AssetKind::Material:
            return ICON_FA_CIRCLE;
        case AssetKind::Scene:
            return ICON_FA_MAP;
        case AssetKind::Prefab:
            return ICON_FA_SHAPES;
        case AssetKind::Other:
            break;
        }
        if (ext == ".hlsl" || ext == ".glsl" || ext == ".shader")
        {
            return ICON_FA_PAINT_BRUSH;
        }
        if (ext == ".ttf" || ext == ".otf")
        {
            return ICON_FA_FONT;
        }
        if (ext == ".json" || ext == ".xml" || ext == ".ini" || ext == ".cfg")
        {
            return ICON_FA_COG;
        }
        return ICON_FA_FILE;
    }

    // File types tint their icon with a theme category colour; the icon shape and the
    // tooltip's "Type" row carry the same information, so colour is never the only cue.
    static ImU32 GetFileTypeColor(const std::string& ext)
    {
        using AssetBrowserDetail::AssetKind;
        switch (AssetBrowserDetail::ClassifyAssetKind(ext))
        {
        case AssetKind::Mesh:
            return Spark::Ui::CategoryColor(0);
        case AssetKind::Texture:
            return Spark::Ui::CategoryColor(1);
        case AssetKind::Audio:
            return Spark::Ui::CategoryColor(2);
        case AssetKind::Script:
            return Spark::Ui::CategoryColor(3);
        default:
            break;
        }
        if (ext == ".hlsl" || ext == ".glsl" || ext == ".shader")
        {
            return Spark::Ui::CategoryColor(4);
        }
        return Spark::Ui::Col(Spark::Ui::Role::TextSecondary);
    }

    static bool DrawAssetPreview(const AssetBrowserDetail::SelectionPreview& preview, ImVec2 pos, float side)
    {
        if (preview.pixels.empty() && preview.projected.empty())
        {
            return false;
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (!preview.pixels.empty())
        {
            const float scale = side / static_cast<float>(std::max(preview.width, preview.height));
            pos.x += (side - preview.width * scale) * 0.5f;
            pos.y += (side - preview.height * scale) * 0.5f;
            for (int y = 0; y < preview.height; ++y)
            {
                for (int x = 0; x < preview.width; ++x)
                {
                    const auto& rgba = preview.pixels[y * preview.width + x];
                    draw->AddRectFilled(ImVec2(pos.x + x * scale, pos.y + y * scale),
                                        ImVec2(pos.x + (x + 1) * scale, pos.y + (y + 1) * scale),
                                        IM_COL32(rgba[0], rgba[1], rgba[2], rgba[3]));
                }
            }
        }
        const auto point = [&](std::size_t index)
        {
            const auto& p = preview.projected[index];
            return ImVec2(pos.x + p[0] * side, pos.y + p[1] * side);
        };
        for (std::size_t i = 0; i + 2 < preview.projected.size(); i += 3)
        {
            draw->AddTriangle(point(i), point(i + 1), point(i + 2), Spark::Ui::Col(Spark::Ui::Role::TextPrimary));
        }
        return true;
    }

    void AssetBrowserPanel::Render()
    {
        if (!IsVisible())
        {
            return;
        }

        if (BeginPanel())
        {
            if (Spark::Ui::BeginPanelToolbar("##AssetBrowserToolbar"))
            {
                ImGui::BeginDisabled(!HasValidProjectRoot());
                if (ImGui::Button(ICON_FA_DOWNLOAD " Import"))
                {
                    ImGui::OpenPopup("ImportAssetPath");
                }
                ImGui::EndDisabled();
                if (!HasValidProjectRoot() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                {
                    ImGui::SetTooltip("Open a project before importing assets");
                }

                if (ImGui::BeginPopup("ImportAssetPath"))
                {
                    Spark::Ui::SubHeader("Enter file path to import");
                    Spark::Ui::KeyValue("Destination", "%s", m_currentFolder.c_str());
                    Spark::Ui::SecondaryText("You can also drop files from your desktop into the editor.");
                    if (ImGui::IsWindowAppearing())
                    {
                        ImGui::SetKeyboardFocusHere();
                    }
                    ImGui::SetNextItemWidth(Spark::Ui::Em(28.0f));
                    const bool enterPressed = ImGui::InputText("##ImportPath", m_importPath, sizeof(m_importPath),
                                                               ImGuiInputTextFlags_EnterReturnsTrue);
                    ImGui::SameLine();
                    if (Spark::Ui::PrimaryButton("Import") || enterPressed)
                    {
                        if (m_importPath[0] != '\0')
                        {
                            if (ImportAsset(m_importPath))
                            {
                                m_importPath[0] = '\0';
                                ImGui::CloseCurrentPopup();
                            }
                        }
                        else
                        {
                            SetOperationResult(false, "Enter a source file path");
                        }
                    }
                    ImGui::SameLine();
                    if (Spark::Ui::SecondaryButton("Cancel"))
                    {
                        m_importPath[0] = '\0';
                        ImGui::CloseCurrentPopup();
                    }
                    if (!m_lastOperationMessage.empty())
                    {
                        Spark::Ui::StatusText(m_lastOperationSucceeded ? Spark::Ui::Status::Success
                                                                       : Spark::Ui::Status::Error,
                                              "%s", m_lastOperationMessage.c_str());
                    }
                    ImGui::EndPopup();
                }

                ImGui::SameLine();
                if (ImGui::Button(ICON_FA_SYNC_ALT " Refresh"))
                {
                    RefreshAssets();
                }
                ImGui::SameLine();
                Spark::Ui::SliderWithValue("##Size", &m_thumbnailSize, 32.0f, 128.0f, "%.0f px", Spark::Ui::Em(5.5f),
                                           "Thumbnail Size");

                // Breadcrumb navigation
                Spark::Ui::ToolbarSeparator();

                std::filesystem::path currentPath = PathFromUtf8(m_currentFolder);
                std::filesystem::path rootPath = PathFromUtf8(m_projectPath);
                std::vector<std::filesystem::path> breadcrumbs;
                std::filesystem::path tempPath = currentPath;
                while (tempPath != rootPath && tempPath.has_parent_path() && tempPath != tempPath.parent_path())
                {
                    breadcrumbs.push_back(tempPath);
                    tempPath = tempPath.parent_path();
                }
                breadcrumbs.push_back(rootPath);
                std::reverse(breadcrumbs.begin(), breadcrumbs.end());

                std::string relative = "Assets";
                for (size_t i = 1; i < breadcrumbs.size(); ++i)
                {
                    relative += "/" + PathToUtf8(breadcrumbs[i].filename());
                }
                const auto measure = [](std::string_view value)
                { return ImGui::CalcTextSize(value.data(), value.data() + value.size()).x; };
                const float breadcrumbWidth = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().FramePadding.x * 2;
                const auto fittedPath = Spark::Ui::FitBreadcrumb(relative, breadcrumbWidth, measure);
                // A very deep leaf can exceed the whole toolbar. Keep the ancestor menu
                // accessible through a compact fallback when root and leaf cannot both fit.
                const auto caption = fittedPath.empty() ? std::string("...") : fittedPath;
                if (measure(caption) <= breadcrumbWidth)
                {
                    if (ImGui::SmallButton((caption + "###AssetBreadcrumb").c_str()) && HasValidProjectRoot())
                    {
                        ImGui::OpenPopup("AssetBreadcrumbFolders");
                    }
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("%s", relative.c_str());
                    }
                }
                if (ImGui::BeginPopup("AssetBreadcrumbFolders"))
                {
                    for (size_t i = 0; i < breadcrumbs.size(); ++i)
                    {
                        ImGui::PushID(static_cast<int>(i));
                        const std::string label = i == 0 ? "Assets" : PathToUtf8(breadcrumbs[i].filename());
                        if (ImGui::Selectable(label.c_str()))
                        {
                            NavigateToFolder(PathToUtf8(breadcrumbs[i]));
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndPopup();
                }

                if (!m_lastOperationMessage.empty())
                {
                    namespace Ui = Spark::Ui;
                    const Ui::Status status = m_lastOperationSucceeded ? Ui::Status::Success : Ui::Status::Error;
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_Text, Ui::ColV(Ui::StatusTextRole(status)));
                    ImGui::TextUnformatted(Ui::StatusGlyph(status));
                    ImGui::PopStyleColor();
                    ImGui::SameLine(0.0f, Ui::Em(0.4f));
                    Ui::TruncatedText(m_lastOperationMessage, 0.0f, Ui::StatusTextRole(status));
                }

                Spark::Ui::EndPanelToolbar();
            }

            // Limit the two scrolling panes so their children do not consume the details region.
            const bool showDetails = !m_selectedAsset.empty() ||
                                     ImGui::GetContentRegionAvail().y >= ImGui::GetTextLineHeightWithSpacing() * 13.f;
            const float detailsHeight =
                showDetails ? std::min(ImGui::GetContentRegionAvail().y * 0.45f,
                                       ImGui::GetTextLineHeightWithSpacing() * (m_selectedAsset.empty() ? 1.5f : 5.0f) +
                                           ImGui::GetStyle().WindowPadding.y * 2.0f)
                            : 0.f;
            ImGui::BeginChild("AssetBrowserBody", ImVec2(0.0f, -detailsHeight));
            if (ImGui::BeginTable("AssetBrowserTable", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
            {
                ImGui::TableSetupColumn("Folders", ImGuiTableColumnFlags_WidthFixed, Spark::Ui::Px(200.0f));
                ImGui::TableSetupColumn("Assets", ImGuiTableColumnFlags_WidthStretch);

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                RenderFolderTree();

                ImGui::TableSetColumnIndex(1);
                Spark::Ui::ClearableSearchField("##AssetFilter", m_searchBuffer, sizeof(m_searchBuffer),
                                                "Search assets, type:Folder, ext:png, status:Stale");
                Spark::Ui::DrawQuickChips(m_typeChips);
                RenderAssetGrid();

                ImGui::EndTable();
            }
            ImGui::EndChild();

            if (showDetails)
            {
                ImGui::Separator();
                RenderAssetDetails();
            }
        }
        EndPanel();
    }

    void AssetBrowserPanel::RenderAssetGrid()
    {
        ImGui::BeginChild("AssetGrid");

        if (!HasValidProjectRoot())
        {
            Spark::Ui::EmptyState(ICON_FA_FOLDER_OPEN, "No project asset root loaded",
                                  "Open a .sparkproject workspace from File > Open Project to browse, filter, and drag "
                                  "meshes, textures, audio, and .spkmat materials.");
            ImGui::EndChild();
            return;
        }

        AssetBrowserDetail::AssetFilterQuery query{m_searchBuffer};
        for (std::size_t i = 0; i < m_typeChips.size(); ++i)
        {
            if (m_typeChips[i].active)
            {
                query.typeMask |= AssetBrowserDetail::AssetKindBit(static_cast<AssetBrowserDetail::AssetKind>(i + 1));
            }
        }

        const AssetBrowserDetail::AssetFilter filter(query);
        if (const char* error = filter.Error())
        {
            if (Spark::Ui::EmptyState(ICON_FA_SEARCH, "Check your search", error, "Clear search"))
            {
                m_searchBuffer[0] = '\0';
            }
            ImGui::EndChild();
            return;
        }

        // The slider stores a logical size. Scale from that value on every frame, including after monitor changes.
        const float thumbnail = Spark::Ui::Px(m_thumbnailSize);
        float panelWidth = ImGui::GetContentRegionAvail().x;
        float cellWidth = thumbnail + ImGui::GetStyle().CellPadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        int columns = 1;
        if (std::isfinite(panelWidth) && std::isfinite(cellWidth) && panelWidth > 0.0f && cellWidth > 0.0f)
        {
            columns = static_cast<int>(std::clamp(std::floor(static_cast<double>(panelWidth) / cellWidth), 1.0, 64.0));
        }
        std::string requestedFolder;

        if (ImGui::BeginTable("AssetGridTable", columns))
        {
            int itemIndex = 0;
            for (const auto& folder : m_folders)
            {
                const std::filesystem::path folderPath = PathFromUtf8(folder);
                const std::string folderName = PathToUtf8(folderPath.filename());
                if (!filter.MatchesFolder(folderName))
                {
                    continue;
                }

                if (itemIndex % columns == 0)
                {
                    ImGui::TableNextRow();
                }
                ImGui::TableSetColumnIndex(itemIndex % columns);

                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const ImVec2 size(thumbnail, thumbnail);
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                const float radius = Spark::Ui::Px(5.0f);
                drawList->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y),
                                        Spark::Ui::Col(Spark::Ui::Role::SurfaceRaised), radius);
                drawList->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y),
                                  Spark::Ui::Col(Spark::Ui::Role::BorderSubtle), radius);

                const char* icon = ICON_FA_FOLDER;
                const ImVec2 iconSize = ImGui::CalcTextSize(icon);
                drawList->AddText(ImVec2(pos.x + (size.x - iconSize.x) * 0.5f,
                                         pos.y + (size.y - iconSize.y) * 0.5f - Spark::Ui::Px(4.0f)),
                                  Spark::Ui::CategoryColor(5), icon);

                ImGui::SetCursorScreenPos(pos);
                if (ImGui::InvisibleButton(("##folder_" + folder).c_str(), size, ImGuiButtonFlags_EnableNav))
                {
                    requestedFolder = folder;
                }
                if (ImGui::IsItemHovered() || ImGui::IsItemFocused())
                {
                    drawList->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y),
                                      Spark::Ui::Col(Spark::Ui::Role::AccentFill), radius);
                    ImGui::SetTooltip("Open folder: %s", folderName.c_str());
                }

                ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + size.y + Spark::Ui::Px(2.0f)));
                Spark::Ui::TruncatedText(folderName, size.x, Spark::Ui::Role::TextPrimary);
                ++itemIndex;
            }

            for (const auto& asset : m_assets)
            {
                const std::string assetFileName = PathToUtf8(PathFromUtf8(asset).filename());
                const auto foundHealth = m_assetHealth.find(asset);
                const auto health =
                    foundHealth == m_assetHealth.end() ? AssetBrowserDetail::AssetHealth::Missing : foundHealth->second;
                if (!filter.Matches(assetFileName, health))
                {
                    continue;
                }

                if (itemIndex % columns == 0)
                {
                    ImGui::TableNextRow();
                }
                ImGui::TableSetColumnIndex(itemIndex % columns);

                std::filesystem::path assetPath = PathFromUtf8(asset);
                std::string ext = PathToUtf8(assetPath.extension());
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::string filename = PathToUtf8(assetPath.filename());
                const char* fileIcon = GetFileTypeIcon(ext);
                ImU32 iconColor = GetFileTypeColor(ext);

                // Thumbnail
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                ImVec2 pos = ImGui::GetCursorScreenPos();
                ImVec2 size(thumbnail, thumbnail);

                bool isSelected = (asset == m_selectedAsset);
                const ImU32 bgColor =
                    Spark::Ui::Col(isSelected ? Spark::Ui::Role::SurfaceSelected : Spark::Ui::Role::SurfaceRaised);
                const ImU32 borderColor =
                    Spark::Ui::Col(isSelected ? Spark::Ui::Role::AccentFill : Spark::Ui::Role::BorderSubtle);
                const float radius = Spark::Ui::Px(4.0f);

                drawList->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bgColor, radius);
                // The selected thumbnail also gets a thicker outline, not just a different hue.
                drawList->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), borderColor, radius, 0,
                                  isSelected ? 2.0f * Spark::Ui::Scale() : 1.0f);

                const float inset = Spark::Ui::Px(4.0f);
                if (!isSelected || m_preview.path != asset ||
                    !DrawAssetPreview(m_preview, ImVec2(pos.x + inset, pos.y + inset), thumbnail - 2 * inset))
                {
                    const ImVec2 iconSize = ImGui::CalcTextSize(fileIcon);
                    const ImVec2 center(pos.x + (size.x - iconSize.x) * 0.5f,
                                        pos.y + (size.y - iconSize.y) * 0.5f - inset);
                    drawList->AddText(center, iconColor, fileIcon);
                }

                // Click handling
                ImGui::SetCursorScreenPos(pos);
                const bool activated = ImGui::InvisibleButton(asset.c_str(), size, ImGuiButtonFlags_EnableNav);
                if (activated || ImGui::IsItemClicked())
                {
                    SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Asset selected: %s", filename.c_str());
                    m_selectedAsset = asset;
                }
                const bool enter =
                    activated && ImGui::IsItemFocused() &&
                    (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
                if (ext == ".spkmat" &&
                    (enter || (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))))
                {
                    OpenAsset(asset);
                }

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                {
                    const std::string reference = IsContainedByProject(assetPath)
                                                      ? MakeAssetDragReference(assetPath, PathFromUtf8(m_projectPath))
                                                      : std::string{};
                    if (!reference.empty())
                    {
                        ImGui::SetDragDropPayload(kAssetDragPayloadType, reference.c_str(), reference.size() + 1);
                        ImGui::Text("%s", filename.c_str());
                        ImGui::TextDisabled("%s", reference.c_str());
                    }
                    ImGui::EndDragDropSource();
                }

                // Hover tooltip
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::Text("%s %s", fileIcon, filename.c_str());
                    Spark::Ui::KeyValue("Type", "%s", ext.empty() ? "Unknown" : ext.c_str());
                    Spark::Ui::KeyValue("Health", "%s", AssetBrowserDetail::AssetHealthLabel(health).data());
                    try
                    {
                        if (std::filesystem::exists(assetPath))
                        {
                            auto fsize = std::filesystem::file_size(assetPath);
                            if (fsize > 1024 * 1024)
                            {
                                Spark::Ui::KeyValue("Size", "%.1f MB", fsize / (1024.0f * 1024.0f));
                            }
                            else if (fsize > 1024)
                            {
                                Spark::Ui::KeyValue("Size", "%.1f KB", fsize / 1024.0f);
                            }
                            else
                            {
                                Spark::Ui::KeyValue("Size", "%lld bytes", (long long)fsize);
                            }
                        }
                    }
                    catch (...)
                    {
                    }
                    ImGui::EndTooltip();
                }

                // Filename below thumbnail (truncated)
                ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + size.y + Spark::Ui::Px(2.0f)));
                Spark::Ui::TruncatedText(filename, size.x, Spark::Ui::Role::TextPrimary, nullptr,
                                         Spark::Ui::EllipsisPosition::Middle);
                const auto healthStatus = health == AssetBrowserDetail::AssetHealth::Valid ? Spark::Ui::Status::Success
                                          : health == AssetBrowserDetail::AssetHealth::MissingSidecar ||
                                                  health == AssetBrowserDetail::AssetHealth::Stale
                                              ? Spark::Ui::Status::Warning
                                              : Spark::Ui::Status::Error;
                Spark::Ui::TruncatedText(AssetBrowserDetail::AssetHealthLabel(health), size.x,
                                         Spark::Ui::StatusTextRole(healthStatus));

                itemIndex++;
            }
            ImGui::EndTable();
            if (itemIndex == 0 && m_searchBuffer[0] == '\0' && query.typeMask == 0)
            {
                Spark::Ui::EmptyState(
                    ICON_FA_DOWNLOAD, "Drop files into the editor",
                    "Choose a folder on the left, then drop your model and its texture maps together.");
            }
            if (itemIndex == 0 && (m_searchBuffer[0] != '\0' || query.typeMask != 0) &&
                Spark::Ui::EmptyState(ICON_FA_SEARCH, "No matching assets",
                                      "Try another filename, type or health filter.", "Clear filter"))
            {
                m_searchBuffer[0] = '\0';
                for (auto& chip : m_typeChips)
                {
                    chip.active = false;
                }
            }
        }

        if (!requestedFolder.empty())
        {
            NavigateToFolder(requestedFolder);
        }

        ImGui::EndChild();
    }

    void AssetBrowserPanel::RenderAssetDetails()
    {
        namespace Ui = Spark::Ui;
        ImGui::BeginChild("AssetDetails");
        if (m_selectedAsset.empty())
        {
            Ui::SecondaryText("Select a file to preview it, or drop files into the editor to import.");
            ImGui::EndChild();
            return;
        }
        if (m_preview.path != m_selectedAsset && HasValidProjectRoot())
        {
            m_preview =
                AssetBrowserDetail::LoadSelectionPreview(PathFromUtf8(m_projectPath), m_selectedAsset, m_assets);
        }

        const float side = ImGui::GetTextLineHeightWithSpacing() * 4.0f;
        if (ImGui::GetContentRegionAvail().x > side + Ui::Em(10.0f) &&
            DrawAssetPreview(m_preview, ImGui::GetCursorScreenPos(), side))
        {
            ImGui::Dummy(ImVec2(side, side));
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        const auto selected = PathFromUtf8(m_selectedAsset);
        const auto relative = PathToUtf8(selected.lexically_relative(PathFromUtf8(m_projectPath)));
        Ui::TruncatedText("Assets/" + relative, 0.0f, Ui::Role::TextPrimary, nullptr, Ui::EllipsisPosition::Middle);
        Ui::TruncatedText(m_preview.description, 0.0f, Ui::Role::TextSecondary);
        if (m_preview.bytes)
        {
            Ui::SecondaryText("%ju bytes", m_preview.bytes);
        }
        const auto& material = m_preview.material;
        if (material.Ready())
        {
            if (Ui::SecondaryButton("Create material"))
            {
                CreateMaterialForAsset(m_selectedAsset);
            }
            else if (ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                Ui::SecondaryText("New PBR material in the current folder");
                Ui::KeyValue("Albedo", "%s", material.albedo.c_str());
                if (!material.normal.empty())
                {
                    Ui::KeyValue("Normal", "%s", material.normal.c_str());
                }
                if (!material.roughness.empty())
                {
                    Ui::KeyValue("Roughness", "%s", material.roughness.c_str());
                }
                ImGui::EndTooltip();
            }
        }
        else if (!material.problem.empty())
        {
            Ui::TruncatedText(material.problem, 0.0f, Ui::Role::TextSecondary);
        }
        ImGui::EndGroup();
        ImGui::EndChild();
    }

} // namespace SparkEditor
