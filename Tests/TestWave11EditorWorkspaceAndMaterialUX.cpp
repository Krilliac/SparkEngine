/// @file TestWave11EditorWorkspaceAndMaterialUX.cpp
/// Headless workspace, gallery and authoring behavior. ImGui and editor-linked codec checks are gated.
#include "TestFramework.h"
#include "SparkUI/QuickChips.h"
#include "SparkUI/WorkspaceLayout.h"
#include "../SparkEditor/Source/Workflow/WorkspacePresets.h"
#include "../SparkEditor/Source/Panels/ViewportHud.h"
#include "../SparkEditor/Source/Panels/AssetBrowserPathUtils.h"
#include "../SparkEditor/Source/Panels/AssetImportDirectory.h"
#include "../SparkEditor/Source/Panels/MaterialEditorParameters.h"
#include "../SparkLauncher/src/LauncherViews.h"
#include "../SparkLauncher/src/LauncherPaths.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../SparkEditor/Source/Panels/AssetBrowserPanel.h"
#include "../SparkEditor/Source/Panels/MaterialEditorMaterialParser.h"
#include "../SparkEditor/Source/Core/EditorDockLayout.h"
#include "SparkUI/Widgets.h"
#endif

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace
{
    namespace Ui = Spark::Ui;
    namespace Ed = SparkEditor;
    namespace Assets = SparkEditor::AssetBrowserDetail;
    namespace Gallery = SparkLauncher;
    namespace fs = std::filesystem;
    using Category = Gallery::GalleryCategory;
    using Health = Gallery::ProjectHealth;
    using Kind = Assets::AssetKind;
    using State = Assets::AssetHealth;
    using Ed::GridSeries;

    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kMax = (std::numeric_limits<float>::max)();
    constexpr Ui::OverlayRect kArea{0, 0, 1200, 800};
    constexpr Ed::CameraBookmark kView{{1, 2, 3}, {1, 2, 8}};

    float Measure(std::string_view text)
    {
        return static_cast<float>(text.size());
    }

    struct TempWorkspace
    {
        fs::path root;

        TempWorkspace()
        {
            const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::canonical(fs::temp_directory_path()) / ("spark-workspace-" + std::to_string(id));
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Workspace fixture already exists");
            }
        }
        TempWorkspace(const TempWorkspace&) = delete;
        TempWorkspace& operator=(const TempWorkspace&) = delete;
        ~TempWorkspace()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    };

    Ed::MaterialDefinition TestMaterial()
    {
        Ed::MaterialDefinition material;
        material.name = "Copper";
        material.shaderPath = "PBR";
        for (const auto* name : {"roughness", "metallic", "aoStrength", "emissionIntensity", "normalStrength"})
        {
            Ed::ShaderParameter param;
            param.name = name;
            param.type = Ed::ShaderParamType::Float;
            material.parameters.push_back(param);
        }
        return material;
    }
} // namespace

TEST(Wave11EditorWorkspace_UnfilteredIncludesUntagged)
{
    constexpr std::array chips{Ui::QuickFilterChip{"Mesh"}};
    EXPECT_TRUE(Ui::MatchesChips(chips, {}));
    EXPECT_TRUE(Ui::MatchesChips(chips, {}, Ui::ChipMatch::All));
}

TEST(Wave11EditorWorkspace_MultiTagIntersectionAndUnion)
{
    constexpr std::array chips{Ui::QuickFilterChip{"Mesh", true}, Ui::QuickFilterChip{"Imported", true}};
    constexpr std::array<std::string_view, 2> tags{"MESH", "imported"};
    const auto one = std::span(tags).first(1);
    EXPECT_TRUE(Ui::MatchesChips(chips, tags, Ui::ChipMatch::All));
    EXPECT_FALSE(Ui::MatchesChips(chips, one, Ui::ChipMatch::All));
    EXPECT_TRUE(Ui::MatchesChips(chips, one));
    EXPECT_FALSE(Ui::MatchesChips(chips, {}));
}

TEST(Wave11EditorWorkspace_TagsAreWholeWords)
{
    const std::array chips{Ui::QuickFilterChip{"Art", true}};
    const std::array<std::string_view, 2> tags{"Cart", "Artist"};
    EXPECT_FALSE(Ui::MatchesChips(chips, tags));
}

TEST(Wave11EditorWorkspace_ExclusiveChipSelection)
{
    std::array chips{Ui::QuickFilterChip{"All", true}, Ui::QuickFilterChip{"Starter"}};
    EXPECT_TRUE(Ui::ToggleChip(chips, 1, true));
    EXPECT_FALSE(chips[0].active);
    EXPECT_FALSE(Ui::ToggleChip(chips, 1, true));
    EXPECT_TRUE(chips[1].active);
    EXPECT_FALSE(Ui::ToggleChip(chips, chips.size(), false));
}

TEST(Wave11EditorWorkspace_IndependentChipToggle)
{
    std::array chips{Ui::QuickFilterChip{"Mesh", true}, Ui::QuickFilterChip{"Script"}};
    EXPECT_TRUE(Ui::ToggleChip(chips, 1, false));
    EXPECT_TRUE(chips[0].active && chips[1].active);
    EXPECT_TRUE(Ui::ToggleChip(chips, 0, false));
    EXPECT_TRUE(!chips[0].active && chips[1].active);
}

TEST(Wave11EditorWorkspace_ChipFlowExactFitWrapsNext)
{
    Ui::ChipFlow flow{100, 4};
    EXPECT_TRUE(flow.Place(48) == 0);
    EXPECT_TRUE(flow.Place(48) == 52);
    EXPECT_TRUE(flow.Place(1) == 0);
}

TEST(Wave11EditorWorkspace_RejectedChipDoesNotAdvance)
{
    Ui::ChipFlow flow{70, 3};
    EXPECT_TRUE(flow.Place(20).has_value());
    for (float width : {-1.f, 0.f, 71.f, kInf, kNan})
    {
        EXPECT_FALSE(flow.Place(width).has_value());
    }
    EXPECT_TRUE(flow.Place(47) == 23);
}

TEST(Wave11EditorWorkspace_ShortcutModifierOrder)
{
    EXPECT_EQ(Ui::FormatShortcut("F", true), std::string("Ctrl+F"));
    EXPECT_EQ(Ui::FormatShortcut("S", true, true, true), std::string("Ctrl+Shift+Alt+S"));
    EXPECT_EQ(Ui::FormatShortcut("Esc"), std::string("Esc"));
    EXPECT_TRUE(Ui::FormatShortcut("", true).empty());
    EXPECT_TRUE(Ui::FormatShortcut("E\n").empty());
}

TEST(Wave11EditorWorkspace_BadgeFitAndRounding)
{
    EXPECT_EQ(Ui::ShortcutBadgeWidth(32, 44, 1), 44.f);
    EXPECT_EQ(Ui::ShortcutBadgeWidth(32.25f, 44, 1), 0.f);
    EXPECT_EQ(Ui::ShortcutBadgeWidth(32.25f, 45, 1), 45.f);
}

TEST(Wave11EditorWorkspace_ControlScaleLimits)
{
    EXPECT_EQ(Ui::ControlScale(0.1f), 0.75f);
    EXPECT_EQ(Ui::ControlScale(1.25f), 1.25f);
    EXPECT_EQ(Ui::ControlScale(kMax), 3.f);
    EXPECT_EQ(Ui::ShortcutBadgeWidth(10, 46, 8), 46.f);
}

TEST(Wave11EditorWorkspace_BadgeRejectsBadMetrics)
{
    for (float invalid : {0.f, -1.f, kNan, kInf})
    {
        EXPECT_EQ(Ui::ShortcutBadgeWidth(30, 90, invalid), 0.f);
        EXPECT_EQ(Ui::ShortcutBadgeWidth(invalid, 90, 1), 0.f);
        EXPECT_EQ(Ui::ShortcutBadgeWidth(30, invalid, 1), 0.f);
    }
    EXPECT_EQ(Ui::ShortcutBadgeWidth(kMax, kMax, 1), 0.f);
}

TEST(Wave11EditorWorkspace_SplitNormalizesWeights)
{
    const auto split = Ui::FitPanes<3>(kArea, false, {1, 3, 2}, {100, 100, 100});
    EXPECT_TRUE(split && (*split)[0] == 200 && (*split)[1] == 600 && (*split)[2] == 400);
}

TEST(Wave11EditorWorkspace_MinimaRedistributeSpace)
{
    const auto split = Ui::FitPanes<3>(kArea, false, {1, 98, 1}, {220, 300, 280});
    EXPECT_TRUE(split && (*split)[0] == 220 && (*split)[1] == 700 && (*split)[2] == 280);
}

TEST(Wave11EditorWorkspace_ExactMinimumHeight)
{
    const auto split = Ui::FitPanes<2>(kArea, true, {1, 100}, {599.5f, 200});
    EXPECT_TRUE(split && (*split)[0] == 600 && (*split)[1] == 200);
    EXPECT_FALSE(Ui::FitPanes<2>(kArea, true, {1, 1}, {600.1f, 200}).has_value());
}

TEST(Wave11EditorWorkspace_PixelRoundTripHasNoDrift)
{
    for (int width = 301; width < 700; ++width)
    {
        const Ui::OverlayRect area{5, 7, static_cast<float>(width), 300};
        const auto panes = Ui::FitPanes<3>(area, false, {2, 7, 3}, {60, 120, 60});
        EXPECT_TRUE(panes && (*panes)[0] + (*panes)[1] + (*panes)[2] == area.width);
        EXPECT_TRUE(panes && Ui::FitPanes(area, false, *panes, {60, 120, 60}) == panes);
    }
}

TEST(Wave11EditorWorkspace_SplitRejectsBadWeightsOrMinima)
{
    for (const float bad : {0.f, -1.f, kInf, kNan})
    {
        EXPECT_FALSE(Ui::FitPanes<2>(kArea, true, {bad, 1}, {10, 10}).has_value());
        EXPECT_FALSE(Ui::FitPanes<2>(kArea, true, {1, 1}, {10, bad}).has_value());
    }
}

TEST(Wave11EditorWorkspace_LargeWeightsDoNotOverflow)
{
    const auto panes = Ui::FitPanes<2>(kArea, true, {kMax, kMax}, {100, 100});
    EXPECT_TRUE(panes && (*panes)[0] == 400 && (*panes)[1] == 400);
}

TEST(Wave11EditorWorkspace_InvalidViewportRejected)
{
    for (float value : {-1.f, 0.f, kInf, kNan, kMax})
    {
        EXPECT_FALSE(Ed::MeasureWorkspace(Ed::kWorkspacePresets[0], {0, 0, value, 800}, 1).has_value());
        EXPECT_FALSE(Ed::MeasureWorkspace(Ed::kWorkspacePresets[0], {0, 0, 1200, value}, 1).has_value());
    }
    EXPECT_FALSE(Ed::MeasureWorkspace(Ed::kWorkspacePresets[0], {kNan, 0, 1200, 800}, 1).has_value());
}

TEST(Wave11EditorWorkspace_PresetFocusAndVisibility)
{
    const auto& presets = Ed::kWorkspacePresets;
    EXPECT_TRUE(presets[0].Shows("SceneView") && !presets[0].Shows("Profiler"));
    EXPECT_TRUE(presets[1].Shows("MaterialEditor") && presets[1].Shows("AssetBrowser"));
    EXPECT_TRUE(presets[2].Shows("LevelStreaming"));
    EXPECT_TRUE(presets[3].Shows("Profiler") && presets[3].Shows("GameView"));
}

TEST(Wave11EditorWorkspace_PresetGeometryReservesDocument)
{
    for (const auto& preset : Ed::kWorkspacePresets)
    {
        const auto size = Ed::MeasureWorkspace(preset, kArea, 1);
        EXPECT_TRUE(size && size->left >= 220 && size->right >= 280 && size->bottom >= 160);
        EXPECT_TRUE(size && size->left + size->right <= 880 && size->bottom <= 600);
        EXPECT_FALSE(Ed::MeasureWorkspace(preset, kArea, 2).has_value());
        EXPECT_FALSE(Ed::MeasureWorkspace(preset, kArea, kNan).has_value());
    }
}

TEST(Wave11EditorWorkspace_BreadcrumbUnchangedAtExactFit)
{
    EXPECT_EQ(Ui::FitBreadcrumb("Assets\\Sky", 10, Measure), std::string("Assets/Sky"));
    EXPECT_EQ(Ui::FitBreadcrumb("Assets", 6, Measure), std::string("Assets"));
}

TEST(Wave11EditorWorkspace_BreadcrumbKeepsNearestAncestor)
{
    EXPECT_EQ(Ui::FitBreadcrumb("Assets/Characters/Hero/Body", 20, Measure), std::string("Assets/.../Hero/Body"));
    EXPECT_EQ(Ui::FitBreadcrumb("Assets/Characters/Hero/Body", 15, Measure), std::string("Assets/.../Body"));
}

TEST(Wave11EditorWorkspace_BreadcrumbPreservesUtf8Leaf)
{
    EXPECT_EQ(Ui::FitBreadcrumb("Assets/Characters/\xe6\xa0\x91", 14, Measure), std::string("Assets/.../\xe6\xa0\x91"));
    EXPECT_TRUE(Ui::FitBreadcrumb("Assets/Characters/\xe6\xa0\x91", 13, Measure).empty());
}

TEST(Wave11EditorWorkspace_BreadcrumbRejectsEscapesBeforeElision)
{
    for (const auto* path : {"../Sky", "A/../B", "A\\..\\B", "F:/A", "/Root", "A//B", "A/./B", "A/.. /B", "A/"})
    {
        EXPECT_TRUE(Ui::FitBreadcrumb(path, 100, Measure).empty());
    }
    EXPECT_FALSE(Ui::ValidBreadcrumbPath(std::string_view("A\0B", 3)));
}

TEST(Wave11EditorWorkspace_BreadcrumbInvalidMeasure)
{
    EXPECT_TRUE(Ui::FitBreadcrumb("Assets", kInf, Measure).empty());
    EXPECT_TRUE(Ui::FitBreadcrumb("Assets", 100, {}).empty());
    EXPECT_TRUE(Ui::FitBreadcrumb("Assets", 100, [](std::string_view) { return kNan; }).empty());
    EXPECT_TRUE(Ui::FitBreadcrumb("Assets", 100, [](std::string_view) { return -1.f; }).empty());
}

TEST(Wave11EditorWorkspace_BinaryGridStepsAndBounds)
{
    EXPECT_TRUE(Ed::StepGrid(0.25f, GridSeries::Binary, 1) == 0.5f);
    EXPECT_TRUE(Ed::StepGrid(0.25f, GridSeries::Binary, -1) == 0.125f);
    EXPECT_TRUE(Ed::StepGrid(64, GridSeries::Binary, 1) == 64);
    EXPECT_TRUE(Ed::StepGrid(0.0625f, GridSeries::Binary, -1) == 0.0625f);
}

TEST(Wave11EditorWorkspace_DecimalGridRoundTrip)
{
    const auto steps = Ed::GridSteps(GridSeries::Decimal);
    for (std::size_t i = 1; i < steps.size(); ++i)
    {
        EXPECT_TRUE(Ed::StepGrid(steps[i - 1], GridSeries::Decimal, 1) == steps[i]);
        EXPECT_TRUE(Ed::StepGrid(steps[i], GridSeries::Decimal, -1) == steps[i - 1]);
    }
}

TEST(Wave11EditorWorkspace_GridSeriesRejectsForeignSteps)
{
    EXPECT_FALSE(Ed::StepGrid(0.1f, GridSeries::Binary, 1).has_value());
    EXPECT_FALSE(Ed::StepGrid(0.125f, GridSeries::Decimal, 1).has_value());
    EXPECT_TRUE(Ed::StepGrid(1, GridSeries::Binary, 0) == 1);
}

TEST(Wave11EditorWorkspace_GridBadInput)
{
    for (const float invalid : {0.f, -1.f, kNan, kInf, kMax})
    {
        EXPECT_FALSE(Ed::StepGrid(invalid, GridSeries::Decimal, 1).has_value());
    }
}

TEST(Wave11EditorWorkspace_AngleClampsToUsefulInterval)
{
    EXPECT_EQ(Ed::ClampAngleSnap(-1), 1.f);
    EXPECT_EQ(Ed::ClampAngleSnap(22.5f), 22.5f);
    EXPECT_EQ(Ed::ClampAngleSnap(kMax), 180.f);
    EXPECT_EQ(Ed::ClampAngleSnap(kNan), Ed::kRotationSnapDegrees);
    EXPECT_EQ(Ed::ClampAngleSnap(kInf), Ed::kRotationSnapDegrees);
}

TEST(Wave11EditorWorkspace_HudReflectsLiveAngle)
{
    const auto rotate = Ed::FormatViewportHud(Ed::ViewportTool::Rotate, true, 1, 2, 60, 45);
    const auto off = Ed::FormatViewportHud(Ed::ViewportTool::Rotate, false, 1, 2, 60, 45);
    EXPECT_EQ(std::string(rotate.snap), std::string("Angle 45 deg"));
    EXPECT_EQ(std::string(off.snap), std::string("Snap off"));
}

TEST(Wave11EditorWorkspace_BookmarkAllTenSlotsIndependent)
{
    Ed::CameraBookmarks slots;
    for (std::size_t i = 0; i < 10; ++i)
    {
        auto view = kView;
        view.eye[0] = static_cast<float>(i);
        EXPECT_FALSE(slots.Recall(i).has_value());
        EXPECT_TRUE(slots.Save(i, view));
    }
    for (std::size_t i = 0; i < 10; ++i)
    {
        const auto view = slots.Recall(i);
        EXPECT_TRUE(view && view->eye[0] == static_cast<float>(i) && view->target == kView.target);
    }
}

TEST(Wave11EditorWorkspace_BookmarkRejectsOutOfRange)
{
    Ed::CameraBookmarks slots;
    EXPECT_FALSE(slots.Save(10, kView));
    EXPECT_FALSE(slots.Save((std::numeric_limits<std::size_t>::max)(), kView));
    EXPECT_FALSE(slots.Recall(10).has_value());
}

TEST(Wave11EditorWorkspace_BookmarkFailedOverwritePreservesView)
{
    Ed::CameraBookmarks slots;
    EXPECT_TRUE(slots.Save(9, kView));
    for (float bad : {kNan, kInf, -kInf})
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            auto view = kView;
            view.eye[axis] = bad;
            EXPECT_FALSE(slots.Save(9, view));
            view = kView;
            view.target[axis] = bad;
            EXPECT_FALSE(slots.Save(9, view));
        }
    }
    const auto saved = slots.Recall(9);
    EXPECT_TRUE(saved && saved->eye == kView.eye && saved->target == kView.target);
}

TEST(Wave11EditorWorkspace_DegenerateOrbitRejected)
{
    EXPECT_FALSE(Ed::BookmarkOrbit({kView.eye, kView.eye}).has_value());
    EXPECT_FALSE(Ed::BookmarkOrbit({{0, 1, 0}, {0, 0, 0}}).has_value());
    EXPECT_FALSE(Ed::BookmarkOrbit({{-kMax, 0, 0}, {kMax, 0, 0}}).has_value());
}

TEST(Wave11EditorWorkspace_OrbitMatchesForwardAndElevation)
{
    const auto front = Ed::BookmarkOrbit(kView);
    EXPECT_TRUE(front && front->distance == 5 && front->yaw == 0 && front->pitch == 0);
    const auto elevated = Ed::BookmarkOrbit({{-3, 4, 0}, {0, 0, 0}});
    EXPECT_TRUE(elevated && elevated->distance == 5 && elevated->yaw > 1.5f && elevated->pitch > 0);
}

TEST(Wave11EditorWorkspace_AssetTypeExtensions)
{
    EXPECT_TRUE(Assets::ClassifyAssetKind(".GLb") == Kind::Mesh);
    EXPECT_TRUE(Assets::ClassifyAssetKind("spkmat") == Kind::Material);
    EXPECT_TRUE(Assets::ClassifyAssetKind(".dds") == Kind::Texture);
    EXPECT_TRUE(Assets::ClassifyAssetKind("WAV") == Kind::Audio);
    EXPECT_TRUE(Assets::ClassifyAssetKind(".sparkprefab") == Kind::Prefab);
    EXPECT_TRUE(Assets::ClassifyAssetKind(".sparkscene") == Kind::Scene);
    EXPECT_TRUE(Assets::ClassifyAssetKind(".as") == Kind::Script);
    EXPECT_TRUE(Assets::ClassifyAssetKind("png2") == Kind::Other);
}

TEST(Wave11EditorWorkspace_AssetTypeMaskUnion)
{
    const Assets::AssetFilterQuery filter{"", Assets::AssetKindBit(Kind::Mesh) | Assets::AssetKindBit(Kind::Material)};
    EXPECT_TRUE(Assets::MatchesAssetFilter("wall.obj", State::Valid, filter));
    EXPECT_TRUE(Assets::MatchesAssetFilter("wall.spkmat", State::Valid, filter));
    EXPECT_FALSE(Assets::MatchesAssetFilter("wall.png", State::Valid, filter));
    EXPECT_EQ(Assets::AssetKindBit(static_cast<Kind>(255)), 0u);
}

TEST(Wave11EditorWorkspace_AssetChipIntersectsSearch)
{
    const Assets::AssetFilterQuery query{"stone EXT:.PNG", Assets::AssetKindBit(Kind::Texture)};
    EXPECT_TRUE(Assets::MatchesAssetFilter("Stone Tile.png", State::Valid, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Dirt.png", State::Valid, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Stone.dds", State::Valid, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Stone.obj", State::Valid, {"stone", query.typeMask}));
}

TEST(Wave11EditorWorkspace_AssetQueryTypesAndNegation)
{
    const Assets::AssetFilterQuery query{"type:mesh -proxy -status:stale"};
    EXPECT_TRUE(Assets::MatchesAssetFilter("Tree.fbx", State::Valid, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Tree_proxy.fbx", State::Valid, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Tree.fbx", State::Stale, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Tree.png", State::Valid, query));
}

TEST(Wave11EditorWorkspace_AssetQuotedStatus)
{
    const Assets::AssetFilterQuery query{R"("sky box" status:"missing sidecar")"};
    EXPECT_TRUE(Assets::MatchesAssetFilter("Sky Box.dds", State::MissingSidecar, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Sky Blue Box.dds", State::MissingSidecar, query));
    EXPECT_FALSE(Assets::MatchesAssetFilter("Sky Box.dds", State::Valid, query));
}

TEST(Wave11EditorWorkspace_MalformedAssetFieldsFailClosed)
{
    for (const auto* text : {"bogus:1", "-unknown:foo", "type:", "ext:\"broken", "-", "\"ok\"oops"})
    {
        EXPECT_FALSE(Assets::MatchesAssetFilter("ok.png", State::Valid, {text}));
    }
    EXPECT_TRUE(Assets::MatchesAssetFilter("ok.png", State::Valid, {" \t "}));
}

TEST(Wave11EditorWorkspace_HealthPrecedence)
{
    Assets::AssetHealthFacts facts;
    facts.sidecarRequired = true;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::MissingSidecar);
    facts.bytes = 0;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::ZeroByte);
    facts.exists = false;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::Missing);
    facts.confined = false;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::UnsafePath);
}

TEST(Wave11EditorWorkspace_HealthStaleRequiresSidecar)
{
    Assets::AssetHealthFacts facts;
    facts.sidecarStale = true;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::Valid);
    facts.sidecarExists = true;
    EXPECT_TRUE(Assets::ClassifyAssetHealth(facts) == State::Stale);
}

TEST(Wave11EditorWorkspace_RelativePathRejection)
{
    EXPECT_TRUE(Assets::SafeRelativeAssetPath("Meshes/rock.fbx"));
    EXPECT_FALSE(Assets::SafeRelativeAssetPath("Meshes/../../rock.fbx"));
    EXPECT_FALSE(Assets::SafeRelativeAssetPath("\\\\share\\rock.fbx"));
    EXPECT_FALSE(Assets::SafeRelativeAssetPath("Meshes\\..\\rock.fbx"));
    EXPECT_TRUE(Assets::PathFromUtf8(std::string_view("A\0B", 3)).empty());
}

TEST(Wave11EditorWorkspace_AssetRootBoundary)
{
    const TempWorkspace fixture;
    const auto assets = fixture.root / "Assets";
    fs::create_directory(assets);
    EXPECT_TRUE(Assets::IsConfinedAssetPath(assets, assets / "leaf.png"));
    EXPECT_FALSE(Assets::IsConfinedAssetPath(assets, fixture.root / "AssetsElsewhere" / "leaf.png"));
    EXPECT_FALSE(Assets::IsConfinedAssetPath(assets, assets / ".." / "Assets" / "leaf.png"));
    EXPECT_TRUE(Assets::InspectAssetHealth(assets, fixture.root / "leaf.png") == State::UnsafePath);
}

TEST(Wave11EditorWorkspace_ImportKeepsVerifiedDirectoryDuringSwap)
{
    const TempWorkspace fixture;
    const auto root = fixture.root / "Assets";
    const auto folder = root / "Textures";
    const auto moved = root / "Original";
    const auto outside = fixture.root / "Outside";
    const auto source = fixture.root / "source.png";
    fs::create_directories(folder);
    fs::create_directory(outside);
    std::ofstream(source, std::ios::binary) << "pixels";

    const Assets::AssetImportDirectory destination(root, folder);
    ASSERT_TRUE(destination.IsOpen());
    // Interleave the replacement deterministically between verification and creation.
    std::error_code error;
    fs::rename(folder, moved, error);
#ifdef _WIN32
    // The directory handle denies FILE_SHARE_DELETE for the entire copy.
    ASSERT_TRUE(error);
    ASSERT_TRUE(destination.CopyNew(source, "tile.png"));
    EXPECT_EQ(fs::file_size(folder / "tile.png"), 6u);
#else
    ASSERT_FALSE(error);
    fs::create_directory_symlink(outside, folder);
    ASSERT_TRUE(destination.CopyNew(source, "tile.png"));
    EXPECT_EQ(fs::file_size(moved / "tile.png"), 6u);
    EXPECT_FALSE(Assets::AssetImportDirectory(root, folder).IsOpen());
#endif
    EXPECT_TRUE(fs::is_empty(outside));
}

TEST(Wave11EditorWorkspace_ImportCreatesOnlyNewLeafFiles)
{
    const TempWorkspace fixture;
    const auto root = fixture.root / "Assets";
    const auto source = fixture.root / "source.bin";
    fs::create_directory(root);
    std::ofstream(source, std::ios::binary) << std::string(65539, 'p');
    const Assets::AssetImportDirectory destination(root, root);
    ASSERT_TRUE(destination.IsOpen());
    EXPECT_FALSE(Assets::AssetImportDirectory(root, fixture.root).IsOpen());
    EXPECT_FALSE(destination.CopyNew(source, "../escaped.bin"));
    EXPECT_FALSE(destination.CopyNew(source, fixture.root / "escaped.bin"));
    EXPECT_FALSE(fs::exists(fixture.root / "escaped.bin"));
    const fs::path name(u8"résumé.bin");
    ASSERT_TRUE(destination.CopyNew(source, name));
    std::ofstream(source, std::ios::binary) << "replacement";
    EXPECT_FALSE(destination.CopyNew(source, name));
    EXPECT_EQ(fs::file_size(root / name), 65539u);
#ifndef _WIN32
    fs::create_symlink(fixture.root / "escaped.bin", root / "dangling");
    EXPECT_FALSE(destination.CopyNew(source, "dangling"));
    EXPECT_FALSE(fs::exists(fixture.root / "escaped.bin"));
#endif
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave11EditorWorkspace_ImportPreservesExistingAssetAndSuffixesCopy)
{
    const TempWorkspace fixture;
    const auto root = fixture.root / "Assets";
    const auto folder = root / "Textures";
    const auto source = fixture.root / "tile.png";
    fs::create_directories(folder);
    std::ofstream(folder / "tile.png") << "old";
    std::ofstream(source) << "imported";
    Ed::AssetBrowserPanel panel;
    panel.SetProjectPath(Assets::PathToUtf8(root));
    ASSERT_TRUE(panel.NavigateToFolder(Assets::PathToUtf8(folder)));
    ASSERT_TRUE(panel.ImportAsset(Assets::PathToUtf8(source)));
    EXPECT_EQ(fs::file_size(folder / "tile.png"), 3u);
    EXPECT_EQ(fs::file_size(folder / "tile_1.png"), 8u);
}
#endif

TEST(Wave11EditorWorkspace_AssetSidecarOnDisk)
{
    const TempWorkspace fixture;
    const auto mesh = fixture.root / "Tree.fbx";
    const auto meta = fixture.root / "Tree.fbx.meta";
    std::ofstream(mesh) << "mesh";
    EXPECT_TRUE(Assets::InspectAssetHealth(fixture.root, mesh) == State::MissingSidecar);
    std::ofstream(meta) << "metadata";
    const auto sourceTime = fs::last_write_time(mesh);
    fs::last_write_time(meta, sourceTime - std::chrono::hours(1));
    EXPECT_TRUE(Assets::InspectAssetHealth(fixture.root, mesh) == State::Stale);
    fs::last_write_time(meta, sourceTime + std::chrono::hours(1));
    EXPECT_TRUE(Assets::InspectAssetHealth(fixture.root, mesh) == State::Valid);
    fs::resize_file(mesh, 0);
    EXPECT_TRUE(Assets::InspectAssetHealth(fixture.root, mesh) == State::ZeroByte);
}

TEST(Wave11EditorWorkspace_PbrClosedBounds)
{
    EXPECT_TRUE(Ed::ValidatePbrParameters({0, 1, 0, 0, 2}));
    EXPECT_TRUE(Ed::ValidatePbrParameters({1, 0, 1, 42, 0}));
    EXPECT_FALSE(Ed::ValidatePbrParameters({1.01f, 0, 1, 0, 1}));
    EXPECT_FALSE(Ed::ValidatePbrParameters({0, -0.01f, 1, 0, 1}));
    EXPECT_FALSE(Ed::ValidatePbrParameters({0, 1, 1.1f, 0, 1}));
}

TEST(Wave11EditorWorkspace_PbrClampRepairsEveryChannel)
{
    Ed::PbrParameters values;
    EXPECT_TRUE(Ed::ClampPbrParameters({-4, 8, -2, -1, 7}, values));
    EXPECT_TRUE(values.roughness == 0 && values.metallic == 1 && values.ambientOcclusion == 0);
    EXPECT_TRUE(values.emissiveIntensity == 0 && values.normalScale == 2);
    EXPECT_TRUE(Ed::ValidatePbrParameters(values));
}

TEST(Wave11EditorWorkspace_PbrNonFiniteRejectsTransaction)
{
    Ed::PbrParameters output{1, 1, 1, 3, 1};
    for (const float bad : {kNan, kInf, -kInf})
    {
        EXPECT_FALSE(Ed::ClampPbrParameters({bad, 0, 1, 2, 0}, output));
        EXPECT_FALSE(Ed::ClampPbrParameters({0, bad, 1, 2, 0}, output));
        EXPECT_FALSE(Ed::ClampPbrParameters({0, 0, bad, 2, 0}, output));
        EXPECT_FALSE(Ed::ClampPbrParameters({0, 0, 1, bad, 0}, output));
        EXPECT_FALSE(Ed::ClampPbrParameters({0, 0, 1, 2, bad}, output));
        EXPECT_TRUE(output.roughness == 1 && output.emissiveIntensity == 3);
    }
}

TEST(Wave11EditorWorkspace_PbrEmissiveAndNormalLimits)
{
    EXPECT_FALSE(Ed::ValidatePbrParameters({1, 1, 1, -0.1f, 1}));
    EXPECT_FALSE(Ed::ValidatePbrParameters({1, 1, 1, 0, 2.1f}));
    EXPECT_FALSE(Ed::ValidatePbrParameters({1, 1, 1, 0, -0.1f}));
    EXPECT_TRUE(Ed::ValidatePbrParameters({1, 1, 1, kMax, 0}));
}

TEST(Wave11EditorWorkspace_PbrPresetsChangeChannelSummary)
{
    auto material = TestMaterial();
    EXPECT_TRUE(Ed::ApplyPbrParameters(material, Ed::PbrPreset(Ed::MaterialPreset::PolishedMetal)));
    EXPECT_TRUE(Ed::SummarizeMaterialChannels(material).metallic);
    EXPECT_TRUE(Ed::ApplyPbrParameters(material, Ed::PbrPreset(Ed::MaterialPreset::Emissive)));
    EXPECT_TRUE(Ed::SummarizeMaterialChannels(material).emissive);
    EXPECT_TRUE(Ed::ApplyPbrParameters(material, Ed::PbrPreset(Ed::MaterialPreset::Dielectric)));
    const auto summary = Ed::SummarizeMaterialChannels(material);
    EXPECT_TRUE(summary.validParameters && !summary.metallic && !summary.emissive);
}

TEST(Wave11EditorWorkspace_PresetNoOpPreservesDirtyFlag)
{
    auto material = TestMaterial();
    const auto metal = Ed::PbrPreset(Ed::MaterialPreset::PolishedMetal);
    EXPECT_TRUE(Ed::ApplyPbrParameters(material, metal));
    EXPECT_TRUE(material.isModified);
    material.isModified = false;
    EXPECT_FALSE(Ed::ApplyPbrParameters(material, metal));
    EXPECT_FALSE(material.isModified);
}

TEST(Wave11EditorWorkspace_PresetRejectsIncompleteOrDuplicateSchema)
{
    auto material = TestMaterial();
    material.parameters.back().name = "metallic";
    EXPECT_FALSE(Ed::ApplyPbrParameters(material, {}));
    material.parameters.pop_back();
    EXPECT_FALSE(Ed::ApplyPbrParameters(material, {}));
    EXPECT_FALSE(material.isModified);
    EXPECT_EQ(Ed::ExtractPbrParameters(material).roughness, 0.f);
}

TEST(Wave11EditorWorkspace_RejectsBuiltInOrWrongScalarType)
{
    auto material = TestMaterial();
    material.isBuiltIn = true;
    EXPECT_FALSE(Ed::ApplyPbrParameters(material, {}));
    material.isBuiltIn = false;
    material.parameters.back().type = Ed::ShaderParamType::Int;
    EXPECT_FALSE(Ed::ApplyPbrParameters(material, {}));
    EXPECT_FALSE(material.isModified);
}

TEST(Wave11EditorWorkspace_TextureHealthStates)
{
    using T = Ed::MaterialTextureHealth;
    EXPECT_TRUE(Ed::ClassifyMaterialTexture("", false, 0) == T::Unassigned);
    EXPECT_TRUE(Ed::ClassifyMaterialTexture("Art/Map.png", true, 16) == T::Ready);
    EXPECT_TRUE(Ed::ClassifyMaterialTexture("Art/Map.png", false, 16) == T::Missing);
    EXPECT_TRUE(Ed::ClassifyMaterialTexture("Art/Map.png", true, 0) == T::Empty);
    EXPECT_TRUE(Ed::ClassifyMaterialTexture("Art/Map.png", true, 42, false) == T::UnsafePath);
}

TEST(Wave11EditorWorkspace_TextureEscapesAreUnsafe)
{
    for (const auto* path : {"../sky.png", "a\\..\\b.png", "a//b", "/absolute", "D:map", "a/.. /b"})
    {
        EXPECT_TRUE(Ed::ClassifyMaterialTexture(path, true, 7) == Ed::MaterialTextureHealth::UnsafePath);
    }
}

TEST(Wave11EditorWorkspace_ChannelsCountAssignedSlots)
{
    auto material = TestMaterial();
    material.textureSlots.resize(3);
    material.textureSlots[1].texturePath = "Art/Normal.png";
    material.parameters[1].floatValues[0] = kInf;
    const auto summary = Ed::SummarizeMaterialChannels(material);
    EXPECT_EQ(summary.assignedTextures, std::size_t{1});
    EXPECT_FALSE(summary.validParameters);
}

TEST(Wave11EditorWorkspace_CategoryDiscovery)
{
    EXPECT_TRUE(Gallery::CategoryForText("First-person shooter") == Category::Action3D);
    EXPECT_TRUE(Gallery::CategoryForText("Action RPG") == Category::RpgMmo);
    EXPECT_TRUE(Gallery::CategoryForText("SparkGameMMO") == Category::RpgMmo);
    EXPECT_TRUE(Gallery::CategoryForText("Real-time Strategy") == Category::StrategyRacing);
    EXPECT_TRUE(Gallery::CategoryForText("Racing") == Category::StrategyRacing);
    EXPECT_TRUE(Gallery::CategoryForText("") == Category::Starter);
}

TEST(Wave11EditorWorkspace_TemplateChipsIntersectSearch)
{
    const Gallery::TemplateEntry game{"City", "City streets", "Drive a car", "Racing", "SparkGameRacing"};
    EXPECT_TRUE(Gallery::TemplateMatchesFilter(game, "drive", Category::StrategyRacing));
    EXPECT_TRUE(Gallery::TemplateMatchesFilter(game, "City", Category::All));
    EXPECT_FALSE(Gallery::TemplateMatchesFilter(game, "City", Category::Action3D));
    EXPECT_FALSE(Gallery::TemplateMatchesFilter(game, "Ocean", Category::StrategyRacing));
}

TEST(Wave11EditorWorkspace_EmptyGenreUsesModule)
{
    const Gallery::TemplateEntry game{"Realm", "A", "B", "", "SparkGameRPG"};
    EXPECT_TRUE(Gallery::TemplateMatchesFilter(game, "realm", Category::RpgMmo));
    EXPECT_FALSE(Gallery::TemplateMatchesFilter(game, "", Category::Starter));
}

TEST(Wave11EditorWorkspace_RecentChipsAndMissingFilter)
{
    const auto matches = [](std::string_view text, bool hide, Category category)
    {
        return Gallery::ProjectMatchesFilter("City", "Projects/Street", false, hide, text, category,
                                             Category::Action3D);
    };
    EXPECT_TRUE(matches("street", false, Category::Action3D));
    EXPECT_FALSE(matches("street", true, Category::Action3D));
    EXPECT_FALSE(matches("city", false, Category::Starter));
    EXPECT_FALSE(matches("ocean", false, Category::All));
}

TEST(Wave11EditorWorkspace_ProjectHealthPriority)
{
    EXPECT_TRUE(Gallery::ClassifyProjectHealth({}) == Health::Healthy);
    EXPECT_TRUE(Gallery::ClassifyProjectHealth({false, false, false, false}) == Health::ReparseOrUnsafePath);
    EXPECT_TRUE(Gallery::ClassifyProjectHealth({true, false, false, false}) == Health::MissingDirectory);
    EXPECT_TRUE(Gallery::ClassifyProjectHealth({true, true, false, false}) == Health::MissingProjectManifest);
    EXPECT_TRUE(Gallery::ClassifyProjectHealth({true, true, true, false}) == Health::SdkMismatch);
}

TEST(Wave11EditorWorkspace_ProjectHealthBadgeLabelsAreDistinct)
{
    constexpr std::array states{Health::Healthy, Health::MissingDirectory, Health::MissingProjectManifest,
                                Health::SdkMismatch, Health::ReparseOrUnsafePath};
    for (const auto a : states)
    {
        EXPECT_FALSE(Gallery::ProjectHealthLabel(a).empty());
        for (const auto b : states)
        {
            EXPECT_TRUE(a == b || Gallery::ProjectHealthLabel(a) != Gallery::ProjectHealthLabel(b));
        }
    }
}

TEST(Wave11EditorWorkspace_MissingProjectDirectoryAndManifest)
{
    const TempWorkspace fixture;
    const auto path = fixture.root / "project" / "Play.sparkproject";
    const auto preview = [&] { return Gallery::InspectProjectPreview(Assets::PathToUtf8(path), "", "1"); };
    EXPECT_TRUE(preview().health == Health::MissingDirectory);
    fs::create_directory(path.parent_path());
    EXPECT_TRUE(preview().health == Health::MissingProjectManifest);
    std::ofstream(path) << "{}";
    EXPECT_TRUE(preview().health == Health::MissingProjectManifest);
}

TEST(Wave11EditorWorkspace_ProjectManifestOverridesStaleHistory)
{
    const TempWorkspace fixture;
    const auto path = fixture.root / "Play.sparkproject";
    std::ofstream(path) << R"({"name":"Play","engineVersion":"1","modules":["SparkGameRPG"]})";
    const auto preview = Gallery::InspectProjectPreview(Assets::PathToUtf8(path), "0", "1");
    EXPECT_TRUE(preview.health == Health::Healthy);
    EXPECT_TRUE(preview.category == Category::RpgMmo);
    EXPECT_TRUE(Gallery::InspectProjectPreview(Assets::PathToUtf8(path), "2", "2").health == Health::SdkMismatch);
}

TEST(Wave11EditorWorkspace_ProjectRejectsEscapesAndWrongExtension)
{
    for (const auto* path : {"../Outside.sparkproject", "Folder/../Play.sparkproject", "Title.json", ""})
    {
        EXPECT_TRUE(Gallery::InspectProjectPreview(path, "", "").health == Health::ReparseOrUnsafePath);
    }
}

TEST(Wave11EditorWorkspace_CardColumnsBoundaryFits)
{
    using Gallery::LauncherLayout::CardGridColumns;
    EXPECT_EQ(CardGridColumns(319, 100, 10, 1), 2);
    EXPECT_EQ(CardGridColumns(320, 100, 10, 1), 3);
    EXPECT_EQ(CardGridColumns(10, 100, 10, 1), 1);
    EXPECT_EQ(CardGridColumns(300, 100, 0, 1), 3);
}

TEST(Wave11EditorWorkspace_CardGridDpiLimits)
{
    using Gallery::LauncherLayout::CardGridColumns;
    EXPECT_EQ(CardGridColumns(240, 100, 10, 0.1f), 3);
    EXPECT_EQ(CardGridColumns(630, 100, 10, 10), 2);
    EXPECT_EQ(CardGridColumns(320, 100, 10, 2), 1);
}

TEST(Wave11EditorWorkspace_CardGridRejectsInvalidGeometry)
{
    using Gallery::LauncherLayout::CardGridColumns;
    for (const float bad : {-1.f, 0.f, kInf, kNan})
    {
        EXPECT_EQ(CardGridColumns(bad, 100, 10, 1), 0);
        EXPECT_EQ(CardGridColumns(320, bad, 10, 1), 0);
        EXPECT_EQ(CardGridColumns(320, 100, 10, bad), 0);
    }
    EXPECT_EQ(CardGridColumns(320, 100, -1, 1), 0);
    EXPECT_EQ(CardGridColumns(320, 100, kNan, 1), 0);
}

TEST(Wave11EditorWorkspace_CardGridAvoidsIntegerOverflow)
{
    EXPECT_EQ(Gallery::LauncherLayout::CardGridColumns(kMax, 1, 0, 1), (std::numeric_limits<int>::max)());
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    struct WorkspaceFrame
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        explicit WorkspaceFrame(float windowWidth)
        {
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1600, 1000);
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(windowWidth, 500));
            ImGui::Begin("##WorkspacePresetTest");
        }
        WorkspaceFrame(const WorkspaceFrame&) = delete;
        WorkspaceFrame& operator=(const WorkspaceFrame&) = delete;
        ~WorkspaceFrame()
        {
            ImGui::End();
            ImGui::EndFrame();
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    };
} // namespace

TEST(Wave11EditorWorkspace_ImGuiWrapsChipsInsideNarrowWindow)
{
    const WorkspaceFrame frame(145);
    std::array chips{Ui::QuickFilterChip{"Material", true}, Ui::QuickFilterChip{"Texture"},
                     Ui::QuickFilterChip{"Strategy & Racing"}};
    const auto origin = ImGui::GetCursorScreenPos();
    const float right = origin.x + ImGui::GetContentRegionAvail().x;
    EXPECT_FALSE(Ui::DrawQuickChips(chips));
    EXPECT_TRUE(ImGui::GetItemRectMax().x <= right);
    EXPECT_TRUE(ImGui::GetItemRectMin().y >= origin.y + ImGui::GetFrameHeight());
    EXPECT_TRUE(chips[0].active && !chips[1].active && !chips[2].active);
}

TEST(Wave11EditorWorkspace_ImGuiBuildsDistinctPresetPanes)
{
    const WorkspaceFrame frame(900);
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiID root = ImGui::GetID("PresetRoot");
    const float separator = ImGui::GetStyle().DockingSeparatorSize;
    const Ui::OverlayRect area{0, 0, io.DisplaySize.x - 2 * separator,
                               io.DisplaySize.y - Ed::EditorToolbarHeight(1) - 2 * separator};
    for (const auto& preset : Ed::kWorkspacePresets)
    {
        const auto layout = Ed::BuildEditorDockLayout(root, io.DisplaySize, 1, &preset);
        const auto expected = Ed::MeasureWorkspace(preset, area, 1);
        const auto* left = ImGui::DockBuilderGetNode(layout.left);
        const auto* right = ImGui::DockBuilderGetNode(layout.right);
        const auto* bottom = ImGui::DockBuilderGetNode(layout.bottom);
        EXPECT_TRUE(expected && left && right && bottom);
        if (expected && left && right && bottom)
        {
            EXPECT_NEAR(left->Size.x, expected->left, 2.f);
            EXPECT_NEAR(right->Size.x, expected->right, 2.f);
            EXPECT_NEAR(bottom->Size.y, expected->bottom, 2.f);
        }
        EXPECT_TRUE(Ed::BuildEditorDockLayout(root, {0, 0}, 1, &preset).center == 0);
        EXPECT_TRUE(ImGui::DockBuilderGetNode(layout.center) != nullptr);
        ImGui::DockBuilderRemoveNode(root);
    }
}

TEST(Wave11EditorWorkspace_MaterialFloatRoundTrip)
{
    auto material = TestMaterial();
    material.parameters.front().floatValues[0] = std::nextafter(0.5f, 1.0f);
    std::string text;
    EXPECT_TRUE(Ed::SerializeMaterialText(material, text));
    Ed::MaterialDefinition loaded;
    loaded.filePath = "Copper.spkmat";
    EXPECT_TRUE(Ed::ParseMaterialText(text, loaded));
    EXPECT_EQ(Ed::ExtractPbrParameters(loaded).roughness, material.parameters.front().floatValues[0]);
    EXPECT_EQ(loaded.filePath, std::string("Copper.spkmat"));
}

TEST(Wave11EditorWorkspace_MaterialSamplingRoundTrip)
{
    Ed::MaterialDefinition material;
    material.name = "Tile";
    material.shaderPath = "PBR";
    Ed::InitializeStandardPBRParameters(material);
    auto* slot = material.FindTextureSlot("Ambient Occlusion");
    ASSERT_TRUE(slot != nullptr);
    slot->texturePath = "Textures/Stone Floor.png";
    slot->filter = Ed::TextureSlot::FilterMode::Point;
    slot->wrapU = Ed::TextureSlot::WrapMode::Clamp;
    slot->wrapV = Ed::TextureSlot::WrapMode::Mirror;
    slot->tilingU = 1.2345678f;
    std::string text;
    EXPECT_TRUE(Ed::SerializeMaterialText(material, text));
    Ed::MaterialDefinition decoded;
    EXPECT_TRUE(Ed::ParseMaterialText(text, decoded));
    const auto* restored = decoded.FindTextureSlot(slot->name);
    ASSERT_TRUE(restored != nullptr);
    EXPECT_TRUE(restored->texturePath == slot->texturePath && restored->tilingU == slot->tilingU);
    EXPECT_TRUE(restored->filter == slot->filter && restored->wrapU == slot->wrapU && restored->wrapV == slot->wrapV);
}

TEST(Wave11EditorWorkspace_DefaultSamplingRetainsLegacyText)
{
    Ed::MaterialDefinition material;
    EXPECT_TRUE(Ed::ParseMaterialText("name: Tile\nshader: PBR\nparam Tint color 0.1 0.2 0.3 0.4\nalpha_clip 0.33\n",
                                      material));
    std::string text;
    EXPECT_TRUE(Ed::SerializeMaterialText(material, text));
    EXPECT_TRUE(text.find("param Tint color 0.1 0.2 0.3 0.4\n") != std::string::npos);
    EXPECT_TRUE(text.find("alpha_clip 0.33\n") != std::string::npos);
    EXPECT_TRUE(text.find("texture_sampling ") == std::string::npos);
    auto* metallic = material.FindTextureSlot("Metallic");
    ASSERT_TRUE(metallic != nullptr);
    metallic->filter = Ed::TextureSlot::FilterMode::Trilinear;
    EXPECT_TRUE(Ed::SerializeMaterialText(material, text));
    EXPECT_TRUE(text.find("texture_sampling Metallic ") != std::string::npos);
    Ed::MaterialDefinition restored;
    EXPECT_TRUE(Ed::ParseMaterialText(text, restored));
    const auto* slot = restored.FindTextureSlot("Metallic");
    EXPECT_TRUE(slot && slot->filter == Ed::TextureSlot::FilterMode::Trilinear);
}

TEST(Wave11EditorWorkspace_MaterialDecodeRejectsBadScalarsTransactionally)
{
    auto material = TestMaterial();
    for (const auto* field : {"param roughness float -1", "param metallic int 1", "param aoStrength float 1.01",
                              "param emissionIntensity float -1", "param normalStrength float 9", "alpha_clip 1.5",
                              "texture_sampling Albedo 4 0 0"})
    {
        EXPECT_FALSE(Ed::ParseMaterialText(std::string("name: New\nshader: Test\n") + field, material));
        EXPECT_EQ(material.name, std::string("Copper"));
    }
}

TEST(Wave11EditorWorkspace_MaterialEncodingFailureKeepsDestination)
{
    auto material = TestMaterial();
    std::string destination = "previous";
    material.name += "\nname: second";
    EXPECT_FALSE(Ed::SerializeMaterialText(material, destination));
    material.name = "Copper";
    material.parameters.front().floatValues[0] = kNan;
    EXPECT_FALSE(Ed::SerializeMaterialText(material, destination));
    EXPECT_EQ(destination, std::string("previous"));
}
#endif
