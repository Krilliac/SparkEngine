/** @file TestWave15Project.cpp @brief Shared project preflight and keyboard navigation through a real ImGui child. */
#include "TestFramework.h"
#include "Core/ProjectManager.h"
#include "Fixtures/ScopedEditorProfile.h"
#include "Panels/GameModuleSelectorProject.h"
#include "../SparkLauncher/src/LauncherApp.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../SparkLauncher/src/LauncherGalleryInput.h"
#include "../SparkLauncher/src/LauncherTemplateGrid.h"
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using SparkEditor::ProjectManager;
    using SparkEditor::Testing::IsolatedProjectManager;
    using SparkLauncher::NewProjectForm;
    using SparkLauncher::NewProjectValidation;
    using SparkLauncher::PathToUtf8;

    template <std::size_t N> void SetField(char (&buffer)[N], std::string_view text)
    {
        ASSERT_TRUE(text.size() < N);
        std::copy(text.begin(), text.end(), buffer);
        buffer[text.size()] = '\0';
    }
} // namespace

TEST(Wave34Play_RenamedTemplateUsesItsBundledStarterUntilTheProjectIsBuilt)
{
    namespace Play = SparkEditor::ProjectPlay;
    IsolatedProjectManager manager;
    ASSERT_TRUE(manager.Initialize());
    const auto root = fs::canonical(manager.ProfileDirectory());
    const auto package = root / "Templates" / "FPSStarter";
    fs::create_directories(package / "Scenes");
    std::ofstream(package / "template.json") << R"({"name":"FPSStarter","defaultScene":"Scenes/Arena.sparkscene"})";
    std::ofstream(package / "Scenes/Arena.sparkscene") << R"({"version":1,"entities":[]})";
    fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/FPSStarter/spark.modules.json",
                  package / "spark.modules.json");
    manager.SetEngineRoot(PathToUtf8(root / "Templates"));
    // The new project's target deliberately collides with an unrelated bundled starter.
    const auto project = root / "RPGStarter";
    ASSERT_TRUE(manager.CreateProjectFromTemplate("RPGStarter", PathToUtf8(project), "FPSStarter"));
    const auto& info = manager.GetCurrentProject();
    ASSERT_TRUE(info.hasTemplateIdentity);
    ASSERT_EQ(info.modules.size(), size_t{1});
    ASSERT_EQ(info.modules.front(), std::string("RPGStarter"));

    const auto starter = root / "Starters" / Play::NativeModule("FPSStarter");
    const auto other = root / "Starters" / Play::NativeModule("RPGStarter");
    const auto local = project / "build" / Play::NativeModule("RPGStarter");
    std::string error;
    EXPECT_FALSE(Play::SelectModule(project, {other}, error, info.modules.front(), starter).has_value());
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(Play::SelectModule(project, {other, starter}, error, info.modules.front(), starter) == 1u);
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(Play::SelectModule(project, {other, local, starter}, error, info.modules.front(), starter) == 1u);
    EXPECT_TRUE(Play::SelectModule(project, {local, starter, other}, error, info.modules.front(), starter) == 0u);

    // A custom target in the manifest must never silently launch the original starter.
    std::ofstream(project / "spark.modules.json") << R"({"modules":[{"path":"OtherGame.dll"}]})";
    EXPECT_FALSE(Play::SelectModule(project, {local, starter}, error, info.modules.front(), starter).has_value());
    EXPECT_FALSE(error.empty());
    manager.CloseProject();
}

TEST(Wave34Play_AmbiguousProjectBuildsRequireAnExplicitChoice)
{
    namespace Play = SparkEditor::ProjectPlay;
    IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    const auto project = root / "Harbor";
    fs::create_directories(project);
    const auto module = Play::NativeModule("Harbor");
    const auto editor = root / "Editor" / module;
    const auto debug = project / "Debug" / module;
    const auto release = project / "Release" / module;
    const auto manifest = project / "spark.modules.json";
    std::ofstream(manifest) << R"({"modules":[{"path":"Harbor.dll"}]})";
    std::string error;
    EXPECT_TRUE(Play::SelectModule(project, {editor, debug}, error) == 1u);
    EXPECT_FALSE(Play::SelectModule(project, {editor, debug, release}, error).has_value());
    EXPECT_STR_CONTAINS(error, "Several builds");

    std::ofstream(manifest) << R"({"modules":[{"path":"Release/Harbor.dll"}]})";
    EXPECT_FALSE(Play::SelectModule(project, {editor, debug}, error).has_value());
    EXPECT_TRUE(Play::SelectModule(project, {debug, release}, error) == 1u);
    EXPECT_TRUE(error.empty());
    std::ofstream(manifest) << R"({"modules":[{"path":"Harbor.dll"},{"path":"Other.dll"}]})";
    EXPECT_FALSE(Play::SelectModule(project, {release}, error).has_value());
    EXPECT_FALSE(error.empty());
}

TEST(Wave15Project_PortableNameRulesRejectBeforeCreatingParentsOrHistory)
{
    IsolatedProjectManager manager;
    ASSERT_TRUE(manager.Initialize());
    const auto parent = manager.ProfileDirectory() / "NotCreated";
    const auto location = PathToUtf8(parent);
    const std::vector<std::string> invalid{"",
                                           ".",
                                           "..",
                                           " test",
                                           "test ",
                                           "test.",
                                           "a:b",
                                           "a/b",
                                           "a\\b",
                                           "a\tb",
                                           "nul.txt",
                                           "aUx.foo.bar",
                                           "CoM\xC2\xB9.sav",
                                           "lPt\xC2\xB2",
                                           "COM\xC2\xB3",
                                           "CLOCK$",
                                           "CoNiN$.txt",
                                           "CONOUT$",
                                           "\xc0\xaf",
                                           "\xed\xa0\x80",
                                           std::string(121, 'x'),
                                           std::string(119, 'y') + "\xc3\xa9"};
    NewProjectForm form;
    SetField(form.location, location);
    for (const auto& name : invalid)
    {
        SetField(form.name, name);
        const auto editor = ProjectManager::InspectProjectDestination(name, location);
        const auto launcher = NewProjectValidation::Inspect(form, {});
        EXPECT_FALSE(editor.IsValid());
        EXPECT_FALSE(launcher.IsValid());
        EXPECT_TRUE(launcher.projectRoot.empty());
        EXPECT_FALSE(editor.nameError.empty());
        EXPECT_EQ(launcher.FirstError(), editor.nameError);
        EXPECT_TRUE(launcher.locationError.empty());
        EXPECT_FALSE(manager.CreateProject(name, location, SparkEditor::ProjectTemplate::Empty));
    }
    EXPECT_FALSE(fs::exists(parent));
    EXPECT_TRUE(manager.GetRecentProjects().empty());
    EXPECT_FALSE(ProjectManager::InspectProjectDestination(std::string("a\0b", 3), location).IsValid());
}

TEST(Wave15Project_ByteLimitAndDeviceNearMissesRetainTemplateValidation)
{
    IsolatedProjectManager profile;
    NewProjectForm form;
    const auto location = PathToUtf8(profile.ProfileDirectory());
    SetField(form.location, location);
    SparkLauncher::TemplateScenePreview broken;
    broken.blockingError = "Missing startup scene";
    SparkLauncher::TemplateScenePreview empty;
    empty.warning = "Optional preview unavailable";
    const std::vector<std::string> valid{
        std::string(120, 'x'), std::string(118, 'x') + "\xc3\xa9", "COM10", "my.aux", "LPT0", "Console"};
    for (const auto& name : valid)
    {
        SetField(form.name, name);
        const auto blocked = NewProjectValidation::Inspect(form, broken);
        EXPECT_FALSE(blocked.IsValid());
        EXPECT_EQ(blocked.FirstError(), broken.blockingError);
        const auto allowed = NewProjectValidation::Inspect(form, empty);
        EXPECT_TRUE(allowed.IsValid());
        EXPECT_TRUE(allowed.FirstError().empty());
        EXPECT_EQ(PathToUtf8(allowed.projectRoot.filename()), name);
    }
    SetField(form.name, "aux");
    const auto both = NewProjectValidation::Inspect(form, broken);
    EXPECT_FALSE(both.nameError.empty());
    EXPECT_EQ(both.FirstError(), both.nameError);
    EXPECT_EQ(both.templateError, broken.blockingError);
}

TEST(Wave15Project_BadLocationAndFileAncestorsFailClosed)
{
    IsolatedProjectManager profile;
    const auto file = profile.ProfileDirectory() / "record";
    std::ofstream(file, std::ios::binary) << "unchanged";
    ASSERT_TRUE(fs::is_regular_file(file));
    const std::vector<std::string> bad{"", "\xF4\x90\x80\x80", std::string("x\0y", 3), PathToUtf8(file),
                                       PathToUtf8(file / "pending" / "nested")};
    for (const auto& location : bad)
    {
        const auto result = ProjectManager::InspectProjectDestination("Demo", location);
        EXPECT_FALSE(result.IsValid());
        EXPECT_TRUE(result.nameError.empty());
        EXPECT_FALSE(result.locationError.empty());
        EXPECT_TRUE(result.projectRoot.empty());
    }
    const auto occupied = ProjectManager::InspectProjectDestination("record", PathToUtf8(profile.ProfileDirectory()));
    EXPECT_FALSE(occupied.IsValid());
    EXPECT_FALSE(occupied.nameError.empty());
    EXPECT_EQ(fs::file_size(file), 9u);
#ifndef _WIN32
    const auto link = profile.ProfileDirectory() / "unresolved";
    fs::create_directory_symlink(profile.ProfileDirectory() / "missing", link);
    EXPECT_FALSE(
        ProjectManager::InspectProjectDestination("unresolved", PathToUtf8(profile.ProfileDirectory())).IsValid());
    EXPECT_FALSE(ProjectManager::InspectProjectDestination("Demo", PathToUtf8(link / "new")).IsValid());
#endif
}

TEST(Wave15Project_UnicodeNestedDestinationMatchesMaterializationAndRecheck)
{
    IsolatedProjectManager manager;
    ASSERT_TRUE(manager.Initialize());
    const auto root = manager.ProfileDirectory() / "Templates";
    const auto package = root / "FPSStarter";
    fs::create_directories(package / "Scenes");
    std::ofstream(package / "template.json") << R"({"name":"FPSStarter","defaultScene":"Scenes/Arena.sparkscene"})";
    std::ofstream(package / "Scenes/Arena.sparkscene") << R"({"version":1,"entities":[]})";
    manager.SetEngineRoot(PathToUtf8(root));
    const auto parent = manager.ProfileDirectory() / fs::path(u8"Seefahrt-\u6d77") / "Workshop";
    const std::string name = "Caf\xc3\xa9";
    NewProjectForm form;
    SetField(form.location, PathToUtf8(parent));
    SetField(form.name, name);
    const auto preview = SparkLauncher::InspectTemplateScene(package);
    const auto check = NewProjectValidation::Inspect(form, preview);
    ASSERT_TRUE(check.IsValid());
    EXPECT_TRUE(check.projectRoot == (parent / fs::path(u8"Caf\u00e9")).lexically_normal());
    EXPECT_FALSE(fs::exists(parent.parent_path()));
    EXPECT_TRUE(manager.GetRecentProjects().empty());
    ASSERT_TRUE(manager.CreateProjectFromTemplate(name, PathToUtf8(check.projectRoot), "FPSStarter"));
    EXPECT_TRUE(fs::is_regular_file(check.projectRoot / "Scenes" / "Arena.sparkscene"));
    const auto occupied = NewProjectValidation::Inspect(form, preview);
    EXPECT_FALSE(occupied.IsValid());
    EXPECT_FALSE(occupied.nameError.empty());
    const auto before = manager.GetRecentProjects();
    ASSERT_FALSE(before.empty());
    EXPECT_FALSE(manager.CreateProjectFromTemplate(name, PathToUtf8(check.projectRoot), "FPSStarter"));
    const auto after = manager.GetRecentProjects();
    ASSERT_EQ(after.size(), before.size());
    EXPECT_EQ(after.front().path, before.front().path);
    manager.CloseProject();
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    namespace Ui = Spark::Ui;
    struct ProjectUi
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        ProjectUi()
        {
            ImGui::SetCurrentContext(context);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1100.f, 730.f);
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.ConfigMacOSXBehaviors = false;
            unsigned char* pixels = nullptr;
            int w = 0, h = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
            Ui::Install(context, Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::Dark), 1.5f,
                        1.f, false);
        }
        ProjectUi(const ProjectUi&) = delete;
        ProjectUi& operator=(const ProjectUi&) = delete;
        ~ProjectUi()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    };
} // namespace

TEST(Wave15Project_KeyboardSelectionScrollsAcrossReflowAndHandsOffToName)
{
    ProjectUi context;
    auto& io = ImGui::GetIO();
    SparkLauncher::LauncherViewState state;
    auto& nav = state.templateNavigation;
    nav.selected = 0;
    nav.focusSearch = true;
    const std::array<int, 9> ids{0, 1, 2, 3, 4, 5, 6, 7, 8};
    char project[32] = "Harbor";
    bool nameActive = false, selectedVisible = false, searchActive = false;
    bool scrollToTop = false;
    float width = 19.f;
    float height = 16.f;
    bool belowGrid = false;
    const auto frame = [&]
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(Ui::Em(width), Ui::Em(height)));
        ImGui::Begin("##ProjectNav", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        const auto search = SparkLauncher::GallerySearch("##Search", state.templateSearch, nav, "Find a template");
        searchActive = search.active && ImGui::IsItemVisible();
        const int prior = nav.selected;
        if (SparkLauncher::GalleryKeyboard(nav, ids.size(), search))
        {
            state.focusProjectName = true;
        }
        selectedVisible = false;
        SparkLauncher::DrawTemplateCards(
            state.templateGrid, ids, nav.selected, prior != nav.selected, search.active && !search.submitted,
            [&](int id, ImVec2 size)
            {
                ImGui::InvisibleButton("##Select", size, ImGuiButtonFlags_EnableNav);
                if (id == nav.selected)
                {
                    const float y = ImGui::GetWindowPos().y;
                    selectedVisible = ImGui::IsItemVisible() && ImGui::GetItemRectMin().y >= y &&
                                      ImGui::GetItemRectMax().y <= y + ImGui::GetWindowHeight();
                }
                if (scrollToTop && id == 0)
                {
                    ImGui::SetScrollY(0.0f);
                }
            });
        ImGui::Dummy(ImVec2(0.0f, Ui::Em(16.f)));
        SparkLauncher::ProjectInput("##Name", project, state.focusProjectName, state.templateGrid.reflow);
        if (belowGrid)
        {
            ImGui::SetScrollY(ImGui::GetScrollMaxY());
        }
        nameActive = ImGui::IsItemActive() && ImGui::IsItemVisible();
        ImGui::End();
        ImGui::EndFrame();
    };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
    };
    frame();
    frame();
    frame();
    ASSERT_TRUE(searchActive);
    ASSERT_EQ(state.templateGrid.columns, 1);
    for (int i = 0; i < 8; ++i)
    {
        press(ImGuiKey_DownArrow);
    }
    frame();
    EXPECT_EQ(nav.selected, 8);
    EXPECT_TRUE(selectedVisible);
    scrollToTop = true;
    frame();
    scrollToTop = false;
    frame();
    frame();
    EXPECT_FALSE(selectedVisible);
    width = 44.f;
    frame();
    frame();
    frame();
    EXPECT_GT(state.templateGrid.columns, 1);
    EXPECT_TRUE(selectedVisible);
    // Explicit page scroll sticks. On a later resize the search still owns the same selection,
    // even if BeginChild skipped the grid while it was wholly outside the parent clip rectangle.
    const auto settle = [&]
    {
        frame();
        frame();
        frame();
        frame();
    };
    const auto scrollBelowGrid = [&]
    {
        belowGrid = true;
        frame();
        belowGrid = false;
        settle();
        EXPECT_FALSE(selectedVisible);
    };
    scrollBelowGrid();
    width = 19.f;
    settle();
    EXPECT_EQ(state.templateGrid.columns, 1);
    EXPECT_EQ(nav.selected, 8);
    EXPECT_TRUE(selectedVisible);
    scrollBelowGrid();
    height = 13.f;
    settle();
    EXPECT_TRUE(selectedVisible);
    scrollBelowGrid();
    Ui::RequestDpiScale(1.f);
    ASSERT_TRUE(Ui::BeginFrameScale());
    ASSERT_EQ(Ui::DpiScale(), 1.f);
    settle();
    EXPECT_TRUE(selectedVisible);
    EXPECT_EQ(nav.selected, 8);

    press(ImGuiKey_Enter);
    settle();
    ASSERT_TRUE(nameActive);
    width = 44.f;
    Ui::RequestDpiScale(1.5f);
    ASSERT_TRUE(Ui::BeginFrameScale());
    ASSERT_EQ(Ui::DpiScale(), 1.5f);
    settle();
    EXPECT_TRUE(nameActive);
    EXPECT_FALSE(selectedVisible);
    EXPECT_EQ(nav.selected, 8);
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    frame();
    press(ImGuiKey_F);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    frame();
    EXPECT_TRUE(searchActive);
    EXPECT_FALSE(nameActive);
    EXPECT_TRUE(selectedVisible);
    EXPECT_EQ(nav.selected, 8);
}
#endif
