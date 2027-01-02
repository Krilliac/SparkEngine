/**
 * @file ProjectBrowserPanel.cpp
 * @brief Implementation of the project browser panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "ProjectBrowserPanel.h"
#include "../Core/EditorIcons.h"
#include "Utils/LogMacros.h"
#include "../Utils/FolderDialog.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <filesystem>
#include <iostream>
#include <chrono>
#include <ctime>
#include <Spark/Version.h>
#include "SparkUI/Brand.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace fs = std::filesystem;

namespace SparkEditor
{
    namespace
    {
        /// @brief Template card size: an icon row, a name row and three description rows, so the
        ///        card grows with the font instead of clipping at larger UI scales.
        ImVec2 TemplateCardSize()
        {
            const float line = ImGui::GetTextLineHeightWithSpacing();
            return {Spark::Ui::Em(9.0f), Spark::Ui::Px(12.0f) * 2.0f + line * 6.0f};
        }

        std::string_view Utf8Prefix(std::string_view text, size_t limit)
        {
            if (text.size() <= limit)
            {
                return text;
            }
            while (limit > 0 && (static_cast<unsigned char>(text[limit]) & 0xc0) == 0x80)
            {
                --limit;
            }
            return text.substr(0, limit);
        }

        template <size_t N> void CopyProjectPath(char (&buffer)[N], std::string_view path)
        {
            // Never turn an oversized choice into a different, valid destination.
            if (path.size() >= N)
            {
                buffer[0] = '\0';
                return;
            }
            path.copy(buffer, path.size());
            buffer[path.size()] = '\0';
        }

        float MeasureCurrentFontWidth(std::string_view text)
        {
            return text.empty() ? 0.0f : ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
        }

        std::string FitPathWithAsciiEllipsis(std::string_view path, float maxWidth)
        {
            return Spark::Ui::FitTextToWidth(path, maxWidth, MeasureCurrentFontWidth,
                                             Spark::Ui::EllipsisPosition::Middle, "...");
        }
    } // namespace

    ProjectBrowserPanel::ProjectBrowserPanel(ProjectManager* projectManager)
        : EditorPanel("Project Browser", "project_browser_panel"), m_projectManager(projectManager)
    {
        // Default new project path to user's Documents/SparkProjects
#ifdef _WIN32
        wchar_t docPath[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, docPath)))
        {
            const auto path = (fs::path(docPath) / L"SparkProjects").u8string();
            CopyProjectPath(m_newProjectPath, std::string(path.begin(), path.end()));
        }
        else
        {
            CopyProjectPath(m_newProjectPath, "SparkProjects");
        }
#else
        const char* home = getenv("HOME");
        if (home)
        {
            std::string defaultPath = std::string(home) + "/SparkProjects";
            CopyProjectPath(m_newProjectPath, defaultPath);
        }
#endif
    }

    bool ProjectBrowserPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "ProjectBrowserPanel initialized");
        m_isInitialized = true;
        return true;
    }

    void ProjectBrowserPanel::Update(float /*deltaTime*/)
    {
        // Nothing to update
    }

    void ProjectBrowserPanel::Shutdown()
    {
        m_isInitialized = false;
    }

    bool ProjectBrowserPanel::RequestOpenProject(const std::string& projectPath)
    {
        if (m_openProjectRequestHandler)
        {
            return m_openProjectRequestHandler(projectPath);
        }
        return m_projectManager && m_projectManager->OpenProject(projectPath);
    }

    bool ProjectBrowserPanel::RequestCreateProject(const std::string& projectName, const std::string& parentDirectory,
                                                   ProjectTemplate templateType, const std::string& description)
    {
        if (m_createProjectRequestHandler)
        {
            return m_createProjectRequestHandler(projectName, parentDirectory, templateType, description);
        }
        return m_projectManager &&
               m_projectManager->CreateProject(projectName, parentDirectory, templateType, description);
    }

    void ProjectBrowserPanel::ShowNewProject()
    {
        m_showModal = true;
        m_modalOpenPending = true;
        m_activeTab = Tab::NewProject;
        m_createError.clear();
    }

    void ProjectBrowserPanel::ShowOpenProject()
    {
        m_showModal = true;
        m_modalOpenPending = true;
        m_activeTab = Tab::RecentProjects;
        m_openError.clear();
    }

    void ProjectBrowserPanel::ShowBrowser()
    {
        m_showModal = true;
        m_modalOpenPending = true;
        m_activeTab = Tab::RecentProjects;
        m_createError.clear();
        m_openError.clear();
    }

    void ProjectBrowserPanel::Render()
    {
        if (m_showModal)
        {
            RenderModal();
        }
    }

    void ProjectBrowserPanel::RenderModal()
    {
        namespace Ui = Spark::Ui;
        ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImVec2 center = ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                               viewport->WorkPos.y + viewport->WorkSize.y * 0.5f);
        const float maxW = viewport->WorkSize.x - std::min(Ui::Px(48.0f), viewport->WorkSize.x * 0.05f);
        const float maxH = viewport->WorkSize.y - std::min(Ui::Px(48.0f), viewport->WorkSize.y * 0.05f);
        ImVec2 modalSize(std::min(Ui::Px(900.0f), maxW), std::min(Ui::Px(610.0f), maxH));

        constexpr const char* kProjectHubModalId = "Spark Engine — Project Hub###project_browser_modal";
        const bool opening = m_modalOpenPending;
        const Tab requestedTab = m_activeTab;
        if (opening)
        {
            ImGui::OpenPopup(kProjectHubModalId);
            m_modalOpenPending = false;
        }

        ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(modalSize, ImGuiCond_Always);

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoDocking |
                                 ImGuiWindowFlags_NoSavedSettings;

        // True modal popup draws ImGuiCol_ModalWindowDimBg (Role::ModalScrim) cleanly ABOVE all
        // background panels and below the Project Hub window and its child popups/tooltips.
        if (ImGui::BeginPopupModal(kProjectHubModalId, &m_showModal, flags))
        {
            // Studio Hero Header
            {
                const bool stacked = ImGui::GetContentRegionAvail().x < Ui::Em(38.0f);
                const float bannerHeight = Ui::Px(74.0f) + (stacked ? ImGui::GetFrameHeightWithSpacing() : 0.0f);
                const float markSize = Ui::Px(42.0f);
                const float inset = Ui::Px(16.0f);
                const ImVec2 bMin = ImGui::GetCursorScreenPos();
                const ImVec2 bMax(bMin.x + ImGui::GetContentRegionAvail().x, bMin.y + bannerHeight);
                const Ui::Tokens& tokens = Ui::ActiveTokens();
                const float rounding = Ui::Px(tokens.metrics.rCard);
                const Ui::HeroBannerStyle heroStyle = Ui::ChooseHeroBannerStyle(tokens);
                ImDrawList* dl = ImGui::GetWindowDrawList();

                dl->AddRectFilled(bMin, bMax, Ui::Col(Ui::Role::SurfaceRaised), rounding);
                if (heroStyle.gradient)
                {
                    Ui::DrawBrandGradient(dl, bMin, bMax, heroStyle.washAlpha);
                    Ui::DrawBrandGradient(dl, ImVec2(bMin.x, bMax.y - Ui::Px(2.5f)), bMax);
                }
                else
                {
                    dl->AddRect(bMin, bMax, Ui::Col(Ui::Role::BorderStrong), rounding);
                }

                Ui::DrawLogomark(dl, ImVec2(bMin.x + inset + markSize * 0.5f, bMin.y + Ui::Px(37.0f)), markSize,
                                 heroStyle.gradient);

                const float textLeft = bMin.x + inset * 1.8f + markSize;
                ImGui::SetCursorScreenPos(ImVec2(textLeft, bMin.y + Ui::Px(13.0f)));
                {
                    Ui::ScopedFont h1(Ui::FontRole::H1);
                    Ui::TextRole(heroStyle.title, "Spark Engine Studio");
                }
                ImGui::SetCursorScreenPos(ImVec2(textLeft, bMin.y + Ui::Px(41.0f)));
                {
                    Ui::ScopedFont mono(Ui::FontRole::MonoSmall);
#ifdef _WIN32
                    constexpr const char* kBackendLabel = "Direct3D 11";
#else
                    constexpr const char* kBackendLabel = "OpenGL";
#endif
                    Ui::TextRole(heroStyle.caption, "Editor %d.%d.%d  |  C++23 / %s Workstation",
                                 SPARK_ENGINE_VERSION_MAJOR, SPARK_ENGINE_VERSION_MINOR, SPARK_ENGINE_VERSION_PATCH,
                                 kBackendLabel);
                }

                const char* sandboxLabel = ICON_FA_CUBE "  Continue in Sandbox";
                const float btnW = ImGui::CalcTextSize(sandboxLabel).x + ImGui::GetStyle().FramePadding.x * 2.4f;
                const float btnH = ImGui::GetFrameHeight();
                ImGui::SetCursorScreenPos(stacked
                                              ? ImVec2(textLeft, bMin.y + Ui::Px(68.0f))
                                              : ImVec2(bMax.x - inset - btnW, bMin.y + (bannerHeight - btnH) * 0.5f));
                if (Ui::SecondaryButton(sandboxLabel, ImVec2(btnW, btnH)))
                {
                    m_showModal = false;
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Dismiss the Project Hub and work directly in the live 3D sandbox scene");
                }

                ImGui::SetCursorScreenPos(ImVec2(bMin.x, bMax.y + Ui::Px(10.0f)));
            }

            // Tab bar
            if (ImGui::BeginTabBar("ProjectBrowserTabs"))
            {
                if (ImGui::BeginTabItem(ICON_FA_FOLDER_OPEN "  Recent Projects", nullptr,
                                        opening && requestedTab == Tab::RecentProjects ? ImGuiTabItemFlags_SetSelected
                                                                                       : ImGuiTabItemFlags_None))
                {
                    m_activeTab = Tab::RecentProjects;
                    RenderRecentProjects();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(ICON_FA_PLUS "  New Project", nullptr,
                                        opening && requestedTab == Tab::NewProject ? ImGuiTabItemFlags_SetSelected
                                                                                   : ImGuiTabItemFlags_None))
                {
                    m_activeTab = Tab::NewProject;
                    RenderNewProjectForm();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }

            if (!m_showModal)
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        else if (!ImGui::IsPopupOpen(kProjectHubModalId))
        {
            m_showModal = false;
        }
    }

    // ------------------------------------------------------------------
    // Recent Projects tab
    // ------------------------------------------------------------------
    void ProjectBrowserPanel::RenderRecentProjects()
    {
        namespace Ui = Spark::Ui;
        if (!m_projectManager)
        {
            return;
        }

        const auto& recentProjects = m_projectManager->GetRecentProjects();

        ImGui::Spacing();

        // Action & filter toolbar row
        if (Ui::PrimaryButton(ICON_FA_FOLDER_OPEN "  Browse Project...", Ui::Px2(158.0f, 30.0f)))
        {
            std::string path;
            if (BrowseForFolder(path))
            {
                if (RequestOpenProject(path))
                {
                    SPARK_LOG_INFO(Spark::LogCategory::Editor, "ProjectBrowserPanel: accepted project request at '%s'",
                                   path.c_str());
                    m_showModal = false;
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Editor, "ProjectBrowserPanel: failed to open project at '%s'",
                                    path.c_str());
                    m_openError = "Failed to open project at: " + path;
                }
            }
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Ui::Em(16.0f));
        ImGui::InputTextWithHint("##RecentProjectFilter", ICON_FA_SEARCH "  Filter recent projects...", m_recentFilter,
                                 sizeof(m_recentFilter));

        std::size_t missingCount = 0;
        for (const auto& rp : recentProjects)
        {
            if (!rp.valid)
            {
                ++missingCount;
            }
        }
        if (missingCount > 0)
        {
            ImGui::SameLine();
            ImGui::Checkbox("Hide missing", &m_hideMissingProjects);
        }

        if (!m_openError.empty())
        {
            ImGui::Spacing();
            Ui::Banner(Ui::Status::Error, m_openError.c_str(), false);
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (recentProjects.empty())
        {
            Ui::EmptyState(
                ICON_FA_FOLDER_OPEN, "No recent projects",
                "Create a new project from a starter template or browse to an existing .sparkproject folder.");
            return;
        }

        // Recent projects header with Prune Missing + Clear All flush right
        const float headerRightEdge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        const float clearAllWidth = ImGui::CalcTextSize("Clear All").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float pruneWidth = missingCount > 0
                                     ? ImGui::CalcTextSize("Prune Missing").x +
                                           ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x
                                     : 0.0f;
        {
            Ui::ScopedFont strong(Ui::FontRole::Strong);
            ImGui::Text("Recent Workspaces (%zu)", recentProjects.size());
        }
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), headerRightEdge - clearAllWidth - pruneWidth));
        if (missingCount > 0)
        {
            if (ImGui::SmallButton("Prune Missing"))
            {
                std::vector<std::string> stalePaths;
                for (const auto& rp : recentProjects)
                {
                    if (!rp.valid)
                    {
                        stalePaths.push_back(rp.path);
                    }
                }
                for (const std::string& stale : stalePaths)
                {
                    m_projectManager->RemoveRecentProject(stale);
                }
                return;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Remove %zu missing project entries from the recent list", missingCount);
            }
            ImGui::SameLine();
        }
        if (ImGui::SmallButton("Clear All"))
        {
            m_projectManager->ClearRecentProjects();
            return;
        }

        ImGui::Spacing();

        // Project list (SurfaceBase container so the SurfaceSunken scrollbar track + BorderStrong thumb stand out clearly)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Ui::ColV(Ui::Role::SurfaceBase));
        const bool childOpen = ImGui::BeginChild("RecentProjectsList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        ImGui::PopStyleColor();
        if (childOpen)
        {
            int removeIdx = -1;
            const std::string needle = [this]()
            {
                std::string s(m_recentFilter);
                std::transform(s.begin(), s.end(), s.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return s;
            }();

            const float rowPad = Ui::Px(8.0f);
            const float rowIndent = Ui::Px(12.0f);
            const float iconTile = Ui::Px(34.0f);
            const float lineStep = ImGui::GetTextLineHeightWithSpacing();
            const float rowHeight =
                std::max(iconTile + rowPad * 2.0f, rowPad * 2.0f + lineStep + ImGui::GetTextLineHeight());
            const float removeWidth = ImGui::CalcTextSize(ICON_FA_TIMES).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            std::size_t shownRows = 0;

            for (size_t i = 0; i < recentProjects.size(); ++i)
            {
                const auto& rp = recentProjects[i];
                if (m_hideMissingProjects && !rp.valid)
                {
                    continue;
                }
                if (!needle.empty())
                {
                    std::string hay = rp.name + " " + rp.path;
                    std::transform(hay.begin(), hay.end(), hay.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (hay.find(needle) == std::string::npos)
                    {
                        continue;
                    }
                }
                ++shownRows;

                ImGui::PushID(static_cast<int>(i));

                bool selected = false;
                if (ImGui::Selectable("##project_entry", &selected, ImGuiSelectableFlags_AllowDoubleClick,
                                      ImVec2(0.0f, rowHeight)))
                {
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && rp.valid)
                    {
                        if (RequestOpenProject(rp.path))
                        {
                            m_showModal = false;
                        }
                        else
                        {
                            m_openError = "Failed to open: " + rp.path;
                        }
                    }
                }

                const ImVec2 itemMin = ImGui::GetItemRectMin();
                const ImVec2 itemMax = ImGui::GetItemRectMax();
                const float rowRight = itemMax.x;
                ImDrawList* dl = ImGui::GetWindowDrawList();

                // Left project icon badge tile
                const ImVec2 tileMin(itemMin.x + rowIndent, itemMin.y + (rowHeight - iconTile) * 0.5f);
                const ImVec2 tileMax(tileMin.x + iconTile, tileMin.y + iconTile);
                dl->AddRectFilled(tileMin, tileMax, Ui::Col(rp.valid ? Ui::Role::SurfaceRaised : Ui::Role::SurfaceBase),
                                  Ui::Px(5.0f));
                dl->AddRect(tileMin, tileMax, Ui::Col(rp.valid ? Ui::Role::BorderStrong : Ui::Role::BorderSubtle, 0.7f),
                            Ui::Px(5.0f));
                const char* projGlyph = rp.valid ? ICON_FA_CUBE : ICON_FA_FOLDER;
                const ImVec2 glyphSize = ImGui::CalcTextSize(projGlyph);
                dl->AddText(
                    ImVec2(tileMin.x + (iconTile - glyphSize.x) * 0.5f, tileMin.y + (iconTile - glyphSize.y) * 0.5f),
                    Ui::Col(rp.valid ? Ui::Role::AccentText : Ui::Role::TextDisabled), projGlyph);

                // Measure right-side metadata reservation so long paths NEVER overlap version or status badges
                const std::string verText = rp.engineVersion.empty() ? std::string() : ("v" + rp.engineVersion);
                const float verWidth = verText.empty() ? 0.0f : ImGui::CalcTextSize(verText.c_str()).x;
                const float statusLabelWidth =
                    ImGui::CalcTextSize(Ui::StatusGlyph(rp.valid ? Ui::Status::Success : Ui::Status::Warning)).x +
                    Ui::Em(0.5f) + ImGui::CalcTextSize(rp.valid ? "Ready" : "Missing").x;
                const float rightReserved = std::max(verWidth, statusLabelWidth) + removeWidth + rowIndent * 3.0f;

                const float textLeft = tileMax.x + rowIndent;
                const float secondLineY = itemMin.y + rowPad + lineStep;
                const float maxTextWidth = std::max(Ui::Em(8.0f), (rowRight - rightReserved) - textLeft);

                // Line 1: Project Title
                ImGui::SetCursorScreenPos(ImVec2(textLeft, itemMin.y + rowPad));
                {
                    Ui::ScopedFont strong(Ui::FontRole::Strong);
                    Ui::TruncatedText(rp.name, maxTextWidth,
                                      rp.valid ? Ui::Role::TextPrimary : Ui::Role::TextSecondary);
                }

                // Line 2: Middle-ellipsized Monospace Path using explicit "..." ASCII ellipsis & crisp contrast
                ImGui::SetCursorScreenPos(ImVec2(textLeft, secondLineY));
                {
                    Ui::ScopedFont mono(Ui::FontRole::MonoSmall);
                    const std::string fittedPath = FitPathWithAsciiEllipsis(rp.path, maxTextWidth);
                    ImGui::PushStyleColor(ImGuiCol_Text, Ui::ColV(Ui::Role::TextSecondary));
                    ImGui::TextUnformatted(fittedPath.c_str());
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("%s", rp.path.c_str());
                    }
                }

                // Right metadata column: version on line 1, status on line 2, remove button vertically centered
                const float metaRightEdge = rowRight - removeWidth - rowIndent * 2.0f;
                if (!verText.empty())
                {
                    Ui::ScopedFont mono(Ui::FontRole::MonoSmall);
                    const float monoVerW = ImGui::CalcTextSize(verText.c_str()).x;
                    ImGui::SetCursorScreenPos(ImVec2(metaRightEdge - monoVerW, itemMin.y + rowPad));
                    Ui::SecondaryText("%s", verText.c_str());
                }

                ImGui::SetCursorScreenPos(ImVec2(metaRightEdge - statusLabelWidth, secondLineY));
                if (rp.valid)
                {
                    Ui::StatusText(Ui::Status::Success, "Ready");
                }
                else
                {
                    Ui::StatusText(Ui::Status::Warning, "Missing");
                }

                ImGui::SetCursorScreenPos(ImVec2(rowRight - removeWidth - rowIndent,
                                                 itemMin.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f));
                if (ImGui::SmallButton(ICON_FA_TIMES))
                {
                    removeIdx = static_cast<int>(i);
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Remove from recent projects");
                }

                ImGui::PopID();
                ImGui::Separator();
            }

            if (shownRows == 0)
            {
                Ui::EmptyState(ICON_FA_SEARCH, "No matching projects",
                               "Adjust your filter or untick 'Hide missing' to see all entries.");
            }

            if (removeIdx >= 0)
            {
                m_projectManager->RemoveRecentProject(recentProjects[removeIdx].path);
            }
        }
        ImGui::EndChild();
    }

    // ------------------------------------------------------------------
    // New Project tab
    // ------------------------------------------------------------------
    void ProjectBrowserPanel::RenderNewProjectForm()
    {
        namespace Ui = Spark::Ui;
        ImGui::Spacing();

        // Template selection
        Spark::Ui::SubHeader("Choose a Template");

        // One row with room for the keyboard focus ring.
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 cardSize = TemplateCardSize();
        const float selectionHeight = cardSize.y + style.WindowPadding.y * 2.0f + style.ScrollbarSize;
        const float width = ImGui::GetContentRegionAvail().x;
        const float pageHeight = ImGui::GetWindowHeight();
        const float top = ImGui::GetCursorPosY() - ImGui::GetScrollY();
        const bool clipped = top < 0 || top + selectionHeight > pageHeight;
        const bool show = ImGui::BeginChild("TemplateSelection", ImVec2(0.0f, selectionHeight),
                                            ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        const bool reveal = focused && (m_templateWidth != width || m_templateHeight != selectionHeight ||
                                        m_templatePageHeight != pageHeight);
        // Keep the old dimensions until a focused gallery can reveal its actual selected row.
        if (show)
        {
            float cardWidth = cardSize.x;
            float spacing = style.ItemSpacing.x;
            float totalWidth = ImGui::GetContentRegionAvail().x;
            int cols = std::max(1, static_cast<int>((totalWidth + spacing) / (cardWidth + spacing)));

            const bool revealRow = ImGui::IsWindowAppearing() || reveal || (focused && cols != m_templateColumns);
            if (revealRow)
            {
                m_templateWidth = width;
                m_templateHeight = selectionHeight;
                m_templatePageHeight = pageHeight;
                m_templateColumns = cols;
            }

            int idx = 0;
            for (const auto& descriptor : ProjectManager::GetProjectTemplateDescriptors())
            {
                if (idx > 0 && (idx % cols) != 0)
                {
                    ImGui::SameLine(0, spacing);
                }
                RenderTemplateCard(descriptor.type, descriptor.iconText.data());
                if (descriptor.type == m_selectedTemplate && revealRow)
                {
                    ImGui::SetScrollHereY();
                }
                idx++;
            }
        }
        ImGui::EndChild();
        if (reveal && clipped)
        {
            ImGui::SetScrollHereY();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        Ui::SubHeader("Project Settings");
        if (Ui::BeginPropertyGrid("##ProjectSettings"))
        {
            Ui::PropertyLabel("Project Name");
            if (ImGui::InputText("##ProjectName", m_newProjectName, sizeof(m_newProjectName)))
            {
                m_createError.clear();
            }

            Ui::PropertyLabel("Location");
            const float browseWidth = ImGui::CalcTextSize("Browse...").x + style.FramePadding.x * 2.0f;
            const bool inlineBrowse = ImGui::GetContentRegionAvail().x > browseWidth + Ui::Em(8.0f);
            if (inlineBrowse)
            {
                ImGui::SetNextItemWidth(-(browseWidth + style.ItemInnerSpacing.x));
            }
            if (ImGui::InputText("##Location", m_newProjectPath, sizeof(m_newProjectPath)))
            {
                m_createError.clear();
            }
            if (inlineBrowse)
            {
                ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
            }
            if (Ui::SecondaryButton("Browse...##location"))
            {
                std::string path;
                if (BrowseForFolder(path))
                {
                    CopyProjectPath(m_newProjectPath, path);
                    m_createError =
                        path.size() >= sizeof(m_newProjectPath) ? "Choose a shorter path for this project." : "";
                }
            }
            Ui::PropertyLabel("Description");
            if (ImGui::InputTextWithHint("##Description", "Optional", m_newProjectDescription,
                                         sizeof(m_newProjectDescription)))
            {
                m_createError.clear();
            }
            Ui::EndPropertyGrid();
        }

        const auto destination = ProjectManager::InspectProjectDestination(m_newProjectName, m_newProjectPath);
        ImGui::PushTextWrapPos(0.0f);
        if (!m_createError.empty())
        {
            Ui::StatusText(Ui::Status::Error, "%s", m_createError.c_str());
        }
        else if (!destination.IsValid())
        {
            Ui::StatusText(Ui::Status::Error, "%s", destination.FirstError().c_str());
        }
        else
        {
            const auto path = destination.projectRoot.u8string();
            const std::string fullPath(path.begin(), path.end());
            Ui::SecondaryText("Project folder  %s", fullPath.c_str());
        }
        ImGui::PopTextWrapPos();

        ImGui::Spacing();
        {
            Ui::ScopedDisabled disabled(!destination.IsValid(), destination.FirstError().c_str());
            if (Ui::PrimaryButton("Create Project", Ui::Px2(160.0f, 36.0f)))
            {
                m_createError.clear();
                if (RequestCreateProject(m_newProjectName, m_newProjectPath, m_selectedTemplate,
                                         m_newProjectDescription))
                {
                    m_showModal = false;
                    SPARK_LOG_INFO(Spark::LogCategory::Editor,
                                   "ProjectBrowserPanel: accepted create request for '%s' at '%s'", m_newProjectName,
                                   m_newProjectPath);
                }
                else
                {
                    m_createError = "Could not create the project. Check the template files and folder write access.";
                    SPARK_LOG_ERROR(Spark::LogCategory::Editor,
                                    "ProjectBrowserPanel: failed to create project '%s' at '%s'", m_newProjectName,
                                    m_newProjectPath);
                }
            }
        }

        if (ImGui::GetContentRegionAvail().x >= Ui::Px(260.0f) + ImGui::GetStyle().ItemSpacing.x)
        {
            ImGui::SameLine();
        }
        if (Spark::Ui::SecondaryButton("Cancel", Spark::Ui::Px2(100.0f, 36.0f)))
        {
            m_showModal = false;
        }
    }

    void ProjectBrowserPanel::RenderTemplateCard(ProjectTemplate tmpl, const char* icon)
    {
        bool isSelected = (m_selectedTemplate == tmpl);
        std::string name = ProjectManager::GetProjectTemplateName(tmpl);
        std::string desc = ProjectManager::GetProjectTemplateDescription(tmpl);

        ImGui::PushID(static_cast<int>(tmpl));

        const ImVec2 cardSize = TemplateCardSize();
        const float cardPad = Spark::Ui::Px(12.0f);
        const float line = ImGui::GetTextLineHeightWithSpacing();

        const auto select = [&]
        {
            m_selectedTemplate = tmpl;
            m_createError.clear();
        };
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##SelectTemplate", cardSize, ImGuiButtonFlags_EnableNav))
        {
            select();
        }
        ImGui::SetCursorScreenPos(origin);

        // Card background: the selected card is filled and outlined in the accent roles, and a
        // thicker border marks it too so the selection never relies on hue alone.
        const Spark::Ui::ScopedRoleColor cardBg(ImGuiCol_ChildBg, isSelected ? Spark::Ui::Role::SurfaceSelected
                                                                             : Spark::Ui::Role::SurfaceRaised);
        const Spark::Ui::ScopedRoleColor cardBorder(ImGuiCol_Border, isSelected ? Spark::Ui::Role::AccentFill
                                                                                : Spark::Ui::Role::BorderSubtle);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, isSelected ? 2.0f * Spark::Ui::Scale() : 1.0f);

        if (ImGui::BeginChild("##card", cardSize, ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            // Make the child window clickable
            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                select();
            }

            // Center icon
            float iconWidth = ImGui::CalcTextSize(icon).x;
            ImGui::SetCursorPosX((cardSize.x - iconWidth) * 0.5f);
            ImGui::SetCursorPosY(cardPad);
            ImGui::Text("%s", icon);

            // Center name
            float nameWidth = ImGui::CalcTextSize(name.c_str()).x;
            ImGui::SetCursorPosX((cardSize.x - nameWidth) * 0.5f);
            ImGui::SetCursorPosY(cardPad + line * 1.5f);
            ImGui::Text("%s", name.c_str());

            // Short description
            ImGui::SetCursorPosY(cardPad + line * 2.75f);
            ImGui::PushTextWrapPos(cardSize.x - ImGui::GetStyle().WindowPadding.x);
            Spark::Ui::SecondaryText("%s", std::string(Utf8Prefix(desc, 60)).c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();

        ImGui::PopStyleVar();
        ImGui::PopID();
    }

    bool ProjectBrowserPanel::BrowseForFolder(std::string& outPath)
    {
        return SparkEditor::Utils::BrowseForFolder(outPath, "Select Project Folder");
    }

} // namespace SparkEditor
