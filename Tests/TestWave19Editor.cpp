/// @file TestWave19Editor.cpp
/// Exercise the Scene View geometry and document operations without a graphics device.
#include "TestFramework.h"
#include "CommandHistory.h"
#include "Core/EditorDocument.h"
#include "Fixtures/ScopedEditorProfile.h"
#include "Panels/SceneSelection.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "Panels/SceneToolbar.h"
#include <imgui_internal.h>
#endif

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace
{
    namespace Selection = SparkEditor::SceneSelection;

    std::string RootUtf8(const std::filesystem::path& path)
    {
        const auto utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }
} // namespace

TEST(Wave19Editor_ClearBelongsToTheLiveDocumentAndNeverDeletesOrRecordsAnEdit)
{
    SparkEditor::EditorDocument document;
    auto owner = std::make_unique<World>();
    const auto first = owner->CreateEntity("First");
    const auto last = owner->CreateEntity("Gate Sentinel");
    owner->AddComponent<Transform>(last).position = {3, 0, 6};
    World foreign;
    foreign.CreateEntity("Other first");
    const auto alias = foreign.CreateEntity("Other last");
    ASSERT_TRUE(alias == last);
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    history.Clear();
    document.ReplaceWorld(std::move(owner));
    document.SetSelectedEntities({first, last});
    const auto before = document.Capture();
    EXPECT_TRUE(Selection::Active(&document, &foreign) == entt::null);
    Selection::Clear(&document, &foreign, last);
    Selection::Clear(&document, document.GetWorld(), first);
    EXPECT_EQ(document.GetSelectionCount(), std::size_t{2});
    EXPECT_TRUE(Selection::Active(&document, document.GetWorld()) == last);
    Selection::Clear(&document, document.GetWorld(), last);
    EXPECT_EQ(document.GetSelectionCount(), std::size_t{0});
    EXPECT_TRUE(Selection::Active(&document, document.GetWorld()) == entt::null);
    EXPECT_EQ(document.Capture(), before);
    EXPECT_FALSE(history.CanUndo());
    document.SetSelectedEntity(first);
    document.GetWorld()->DestroyEntity(first);
    EXPECT_TRUE(Selection::Active(&document, document.GetWorld()) == entt::null);
}

TEST(Wave19Editor_CiderwakeSentryBracketsCoverTheAuthoredHeightAboveItsPivot)
{
    const auto root = RootUtf8(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "RPGStarter");
    const auto box = Selection::ReadBounds(root, "Assets/Models/Ciderwake/sentry.obj");
    ASSERT_TRUE(box.has_value());
    EXPECT_NEAR(box->low.y, 0.f, .001f);
    EXPECT_NEAR(box->high.y, 1.642f, .002f);
    Transform pose;
    pose.position = {3.63f, 0.f, 6.13f};
    pose.rotation.y = 210.f;
    pose.scale = {1.3f, 1.3f, 1.3f};
    const auto corners = Selection::WorldCorners(*box, pose.GetLocalMatrix());
    ASSERT_TRUE(corners.has_value());
    const auto view = Selection::Fit(*corners, -.62f, .42f, 1196.f / 577.f);
    ASSERT_TRUE(view.has_value());
    EXPECT_NEAR(view->target.y, 1.067f, .003f);
    EXPECT_TRUE(view->distance > 2.f && view->distance < 5.f);
}

TEST(Wave19Editor_BoundsHonorFaceIndicesProjectIdentityAndTheReadBudget)
{
    SparkEditor::Testing::IsolatedProjectManager project;
    const auto& dir = project.ProfileDirectory();
    const auto root = RootUtf8(dir);
    const auto file = dir / "Assets" / "arch.obj";
    ASSERT_TRUE(std::filesystem::create_directory(dir / "Assets"));
    constexpr auto relative = "Assets/arch.obj";
    std::ofstream(file) << "v 12000 0 0\nv -2 0 -1\nv 1 6 2\nv 3 1 0\nf -3 -2 -1\n";
    Selection::MeshBounds cache;
    cache.Observe(root, relative);
    EXPECT_NEAR(cache.Lookup(root, relative).high.x, 3.f, .001f);
    EXPECT_NEAR(cache.Lookup(root, relative).low.z, -1.f, .001f);
    EXPECT_NEAR(cache.Lookup(root + "/other", relative).high.y, .5f, .001f);
    EXPECT_NEAR(cache.Lookup(root, "Assets/new.obj").high.y, .5f, .001f);
    EXPECT_FALSE(Selection::ReadBounds(root, "Assets/../Assets/arch.obj").has_value());
    std::ofstream(file) << "v 1 2 3\nf 1 2 3\n";
    EXPECT_FALSE(Selection::ReadBounds(root, relative).has_value());
    std::ofstream(file) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n#" << std::string(1024 * 1024, 'x');
    EXPECT_FALSE(Selection::ReadBounds(root, relative).has_value());
    cache.Observe(root, relative);
    EXPECT_NEAR(cache.Lookup(root, relative).high.y, 6.f, .001f);
    cache = {};
    cache.Observe(root, relative);
    EXPECT_NEAR(cache.Lookup(root, relative).high.y, .5f, .001f);
}

TEST(Wave19Editor_FramingProjectsEveryParentedCornerInsidePortraitAndWideViews)
{
    using namespace DirectX;
    World world;
    const auto parent = world.CreateEntity("Parent");
    auto& root = world.AddComponent<Transform>(parent);
    root.position = {2.f, -1.f, 7.f};
    root.rotation.y = 43.f;
    root.scale = {-2.f, 1.4f, 1.1f};
    const auto entity = world.CreateEntity("Tilted arch");
    auto& child = world.AddComponent<Transform>(entity);
    child.position = {1.f, 2.f, 0.f};
    child.parent = parent;
    child.rotation.z = 19.f;
    const Selection::Bounds local{{-1.5f, 0.f, -.25f}, {2.f, 2.5f, .25f}};
    const auto points = Selection::WorldCorners(local, child.GetWorldMatrix(world.GetRegistry()));
    ASSERT_TRUE(points.has_value());
    constexpr float yaw = -.62f, pitch = .42f;
    float portrait = 0.f;
    for (float aspect : {.52f, 2.1f})
    {
        const auto framed = Selection::Fit(*points, yaw, pitch, aspect);
        ASSERT_TRUE(framed.has_value());
        if (aspect < 1.f)
        {
            portrait = framed->distance;
        }
        else
        {
            EXPECT_TRUE(portrait > framed->distance);
        }
        const auto& p = framed->target;
        const float d = framed->distance;
        const auto eye = XMVectorSet(p.x - std::sin(yaw) * std::cos(pitch) * d, p.y + std::sin(pitch) * d,
                                     p.z - std::cos(yaw) * std::cos(pitch) * d, 1.f);
        const auto view = XMMatrixLookAtLH(eye, XMLoadFloat3(&p), XMVectorSet(0.f, 1.f, 0.f, 0.f));
        const auto projection = XMMatrixPerspectiveFovLH(XMConvertToRadians(60.f), aspect, .1f, 6000.f);
        for (const auto& point : *points)
        {
            XMFLOAT3 ndc;
            XMStoreFloat3(&ndc, XMVector3TransformCoord(XMLoadFloat3(&point), view * projection));
            EXPECT_TRUE(std::abs(ndc.x) <= .781f && std::abs(ndc.y) <= .781f);
            EXPECT_TRUE(ndc.z > 0.f && ndc.z < 1.f);
        }
    }
}

TEST(Wave19Editor_InvalidProjectionAndNonfiniteGeometryRefuseTheFrameCommand)
{
    Selection::Corners points{};
    EXPECT_FALSE(Selection::Fit(points, 0.f, 0.f, 0.f).has_value());
    EXPECT_FALSE(Selection::Fit(points, 0.f, std::numeric_limits<float>::infinity(), 1.f).has_value());
    points[3].z = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(Selection::Fit(points, 0.f, 0.f, 1.f).has_value());
    Selection::Bounds broken;
    broken.high.x = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(Selection::WorldCorners(broken, DirectX::XMMatrixIdentity()).has_value());
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    namespace Bar = SparkEditor::SceneToolbar;
    namespace Ui = Spark::Ui;

    struct ToolbarFixture
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* local = ImGui::CreateContext();
        ImGuiID frame{}, clear{}, more{};
        bool stacked = false;
        bool inlineTools = false;
        float overflow = 0.f;
        Bar::Selection selection{Bar::Label("Rifle##Display\nRight" + std::string(220, 'a'), 3), true, true, true};

        explicit ToolbarFixture(float dpi)
        {
            ImGui::SetCurrentContext(local);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {2650.f, 1100.f};
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            Ui::Install(local, Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::Dark), dpi,
                        1.f, false);
        }
        ToolbarFixture(const ToolbarFixture&) = delete;
        ToolbarFixture& operator=(const ToolbarFixture&) = delete;
        ~ToolbarFixture()
        {
            ImGui::DestroyContext(local);
            ImGui::SetCurrentContext(previous);
        }

        Bar::Action Draw(float width)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize({width, 440.f});
            ImGui::Begin("##SceneToolbarHost", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
            ASSERT_TRUE(Ui::BeginPanelToolbar("##SceneViewToolbar"));
            auto* row = ImGui::GetCurrentWindow();
            frame = ImGui::GetID(Bar::kFrame);
            ImGui::PushID("ClearSel");
            clear = ImGui::GetID(ICON_FA_TIMES);
            ImGui::PopID();
            ImGui::PushID("SceneTools");
            more = ImGui::GetID(ICON_FA_BARS);
            ImGui::PopID();
            stacked = inlineTools = false;
            const auto action = Bar::Draw(selection,
                                          [&](bool compact)
                                          {
                                              stacked |= compact;
                                              inlineTools |= !compact;
                                              if (!compact)
                                              {
                                                  ImGui::Dummy({Bar::Metrics{}.tools, ImGui::GetFrameHeight()});
                                              }
                                              else
                                              {
                                                  ImGui::Button(Bar::kCamera);
                                              }
                                          });
            Ui::EndPanelToolbar();
            overflow = row->ScrollMax.x;
            ImGui::End();
            ImGui::EndFrame();
            return action;
        }
    };
} // namespace

TEST(Wave19Editor_KeyboardFrameAndClearAreDistinctAndDisabledWithoutSelection)
{
    ToolbarFixture ui(1.f);
    EXPECT_TRUE(ui.selection.name.find('\n') == std::string::npos);
    EXPECT_TRUE(ui.selection.name.find("##Display Right") != std::string::npos);
    ui.Draw(1240.f);
    ui.Draw(1240.f);
    ASSERT_TRUE(ui.inlineTools);
    EXPECT_NEAR(ui.overflow, 0.f, .1f);
    ImGui::ActivateItemByID(ui.frame);
    EXPECT_TRUE(ui.Draw(1240.f) == Bar::Action::Frame);
    ui.Draw(1240.f);
    ImGui::ActivateItemByID(ui.clear);
    EXPECT_TRUE(ui.Draw(1240.f) == Bar::Action::Clear);
    ui.selection = {"No selection"};
    ui.Draw(1240.f);
    ImGui::ActivateItemByID(ui.clear);
    EXPECT_TRUE(ui.Draw(1240.f) == Bar::Action::NoAction);
    ImGui::ActivateItemByID(ui.frame);
    EXPECT_TRUE(ui.Draw(1240.f) == Bar::Action::NoAction);
}

TEST(Wave19Editor_ScaledNarrowDockMovesToolsIntoAReachablePopup)
{
    ToolbarFixture ui(1.75f);
    ui.Draw(2300.f);
    ui.Draw(2300.f);
    ASSERT_TRUE(ui.inlineTools);
    ui.Draw(370.f);
    ui.Draw(370.f);
    EXPECT_FALSE(ui.inlineTools);
    EXPECT_NEAR(ui.overflow, 0.f, .1f);
    ImGui::ActivateItemByID(ui.more);
    ui.Draw(370.f);
    EXPECT_TRUE(ui.stacked);
    ui.Draw(370.f);
    EXPECT_TRUE(ui.stacked);
    EXPECT_NEAR(ui.overflow, 0.f, .1f);
}
#endif
