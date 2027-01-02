/// @file TestWave10EditorDesignAndAuthoring.cpp
/// Production geometry, accessibility and authoring contracts. No window or renderer is needed.
#include "TestFramework.h"
#include "SparkUI/TextFilter.h"
#include "SparkUI/TokenAudit.h"
#include "SparkUI/Viewport.h"
#include "../SparkEditor/Source/Panels/ViewportHud.h"
#include "../SparkEditor/Source/Prefabs/PrefabValidation.h"
#include "../SparkEditor/Source/LevelStreaming/LevelStreamingTypes.h"
#include "../SparkEditor/Source/LevelStreaming/StreamingTileIO.h"
#include "../SparkEditor/Source/Terrain/TerrainValidation.h"
#include "../SparkEditor/Source/Profiler/ProfilerSampleMath.h"
#include "../SparkEditor/Source/UIDesigner/UIDesignerSystem.h"
#include "../SparkLauncher/src/LauncherGallery.h"

#include <cmath>
#include <limits>
#include <memory>
#include <vector>
#include <string_view>
#include <sstream>

#ifdef SPARK_TEST_HAS_IMGUI
#include "Fixtures/ScopedUnboundedFileSize.h"
#include "../SparkEditor/Source/LevelStreaming/LevelStreamingSystem.h"
#include "../SparkEditor/Source/Terrain/TerrainEditor.h"
#include "Graphics/TerrainAssetFormat.h"
#ifdef _WIN32
#include "Core/Platform.h"
#endif
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

namespace
{
    namespace Ui = Spark::Ui;
    constexpr Ui::ViewAxes kFrontView{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    constexpr Ui::OverlayRect kCompass{10, 20, 100, 100};

    float ByteWidth(std::string_view text)
    {
        return static_cast<float>(text.size());
    }
} // namespace

TEST(Wave10EditorDesign_AllBuiltinPalettesPassAudit)
{
    for (auto palette : {Ui::PaletteId::Ember, Ui::PaletteId::Cobalt, Ui::PaletteId::Graphite})
    {
        for (auto appearance : {Ui::Appearance::Dark, Ui::Appearance::Light, Ui::Appearance::HighContrast})
        {
            const auto tokens = Ui::GenerateTokens(Ui::BuiltinSeed(palette), appearance);
            EXPECT_TRUE(Ui::AuditTokens(tokens).empty());
        }
    }
}

TEST(Wave10EditorDesign_AuditDetectsUnreadableFixture)
{
    const auto failures = Ui::AuditTokens(Ui::AuditFailFixture());
    bool detected = false;
    for (const auto& failure : failures)
    {
        detected |= failure.fg == Ui::Role::TextSecondary && failure.rule == "text-contrast" &&
                    failure.ratio < failure.required;
    }
    EXPECT_TRUE(detected);
}

TEST(Wave10EditorDesign_PillAcceptsExactFit)
{
    const auto pill = Ui::FitHudPill({5, 9, 64, 20}, 48, 12, 8, 4);
    EXPECT_TRUE(pill && pill->x == 5 && pill->y == 9 && pill->width == 64 && pill->height == 20);
}

TEST(Wave10EditorDesign_PillRejectsClippedLabel)
{
    EXPECT_FALSE(Ui::FitHudPill({5, 9, 63, 20}, 48, 12, 8, 4).has_value());
    EXPECT_FALSE(Ui::FitHudPill({5, 9, 64, 19}, 48, 12, 8, 4).has_value());
    EXPECT_FALSE(Ui::FitHudPill(kCompass, 48, 12, -1, 4).has_value());
}

TEST(Wave10EditorDesign_PillRejectsInvalidMetrics)
{
    EXPECT_FALSE(Ui::FitHudPill(kCompass, std::numeric_limits<float>::quiet_NaN(), 12, 8, 4).has_value());
    EXPECT_FALSE(Ui::FitHudPill(kCompass, 12, std::numeric_limits<float>::infinity(), 8, 4).has_value());
    EXPECT_FALSE(Ui::FitHudPill({0, 0, 0, 0}, 12, 12, 8, 4).has_value());
}

TEST(Wave10EditorDesign_TriadScreenAxesAndDepth)
{
    const auto tips = Ui::ProjectAxisTriad(kFrontView, kCompass, 10);
    EXPECT_TRUE(tips && tips->front().depth == 1 && tips->back().depth == -1);
    if (tips)
    {
        for (const auto& tip : *tips)
        {
            const float sign = tip.positive ? 1.0f : -1.0f;
            EXPECT_EQ(tip.x, 60.0f + (tip.axis == 0 ? sign * 40.0f : 0.0f));
            EXPECT_EQ(tip.y, 70.0f - (tip.axis == 1 ? sign * 40.0f : 0.0f));
        }
    }
}

TEST(Wave10EditorDesign_TriadTracksCameraYaw)
{
    constexpr Ui::ViewAxes yawed{{{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}}};
    const auto tips = Ui::ProjectAxisTriad(yawed, kCompass, 10);
    EXPECT_TRUE(tips && tips->front().axis == 0 && tips->front().positive);
    EXPECT_TRUE(tips && tips->back().axis == 0 && !tips->back().positive);
}

TEST(Wave10EditorDesign_TriadRejectsDegenerateView)
{
    auto axes = kFrontView;
    axes[1] = axes[0];
    EXPECT_FALSE(Ui::ProjectAxisTriad(axes, kCompass, 10).has_value());
    EXPECT_FALSE(Ui::ProjectAxisTriad({}, kCompass, 10).has_value());
}

TEST(Wave10EditorDesign_TriadRejectsNonFiniteView)
{
    auto axes = kFrontView;
    axes[2][1] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(Ui::ProjectAxisTriad(axes, kCompass, 10).has_value());
    axes[2][1] = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(Ui::ProjectAxisTriad(axes, kCompass, 10).has_value());
}

TEST(Wave10EditorDesign_TriadRejectsInvalidViewport)
{
    EXPECT_FALSE(Ui::ProjectAxisTriad(kFrontView, {10, 20, 0, 100}, 5).has_value());
    EXPECT_FALSE(Ui::ProjectAxisTriad(kFrontView, {10, 20, 100, -1}, 5).has_value());
    EXPECT_FALSE(Ui::ProjectAxisTriad(kFrontView, kCompass, 50).has_value());
    EXPECT_FALSE(Ui::ProjectAxisTriad(kFrontView, {std::numeric_limits<float>::infinity(), 0, 80, 80}, 5).has_value());
}

TEST(Wave10EditorDesign_FitMiddleKeepsMultibyteEnds)
{
    const std::string path = "\xc3\xa9/long/path/\xf0\x9f\x94\xa5";
    const auto shown = Ui::FitTextToWidth(path, 7, ByteWidth, Ui::EllipsisPosition::Middle, "~");
    EXPECT_EQ(shown, std::string("\xc3\xa9~\xf0\x9f\x94\xa5"));
}

TEST(Wave10EditorDesign_FitLeadingDoesNotSplitGlyphs)
{
    const std::string path = "folder/\xe6\xa0\x91";
    EXPECT_EQ(Ui::FitTextToWidth(path, 4, ByteWidth, Ui::EllipsisPosition::Leading, "~"), std::string("~\xe6\xa0\x91"));
    EXPECT_EQ(Ui::FitTextToWidth(path, 3, ByteWidth, Ui::EllipsisPosition::Leading, "~"), std::string("~"));
    EXPECT_TRUE(Ui::FitTextToWidth(path, 2, ByteWidth).empty());
}

TEST(Wave10EditorDesign_HierarchyFilterCaseAndUtf8)
{
    EXPECT_TRUE(Ui::ContainsIgnoreCase("Key Light", "LiGHt"));
    EXPECT_TRUE(Ui::ContainsIgnoreCase("Cam\xc3\xa9ra", "CAM\xc3\xa9"));
    EXPECT_TRUE(Ui::ContainsIgnoreCase("Root", ""));
    EXPECT_FALSE(Ui::ContainsIgnoreCase("Key Light", "Lights"));
    EXPECT_FALSE(Ui::ContainsIgnoreCase("Cam\xc3\xa9ra", "camera"));
}

TEST(Wave10EditorDesign_HudTranslationGrid)
{
    const auto move = SparkEditor::FormatViewportHud(SparkEditor::ViewportTool::Move, true, 0.25f, 3, 50);
    EXPECT_EQ(std::string_view(move.tool), std::string_view("Translate"));
    EXPECT_EQ(std::string_view(move.snap), std::string_view("Grid 0.25 m"));
    EXPECT_EQ(std::string_view(move.camera), std::string_view("Speed 3.0 m/s"));
    EXPECT_EQ(std::string_view(move.timing), std::string_view("50 FPS  /  20.0 ms"));
}

TEST(Wave10EditorDesign_HudAngleAndScaleUseToolIncrements)
{
    const auto rotate = SparkEditor::FormatViewportHud(SparkEditor::ViewportTool::Rotate, true, 2, 3, 60);
    const auto scale = SparkEditor::FormatViewportHud(SparkEditor::ViewportTool::Scale, true, 2, 3, 60);
    EXPECT_EQ(std::string_view(rotate.snap), std::string_view("Angle 15 deg"));
    EXPECT_EQ(std::string_view(scale.snap), std::string_view("Step 0.1"));
}

TEST(Wave10EditorDesign_HudMissingTelemetryAndSnapOff)
{
    const auto hud = SparkEditor::FormatViewportHud(SparkEditor::ViewportTool::Move, false, 1,
                                                    std::numeric_limits<float>::infinity(), 0);
    EXPECT_EQ(std::string_view(hud.snap), std::string_view("Snap off"));
    EXPECT_EQ(std::string_view(hud.camera), std::string_view("Speed --"));
    EXPECT_EQ(std::string_view(hud.timing), std::string_view("-- FPS  /  -- ms"));
}

TEST(Wave10EditorDesign_PrefabParentChainAcceptsRoot)
{
    const auto parent = [](uint64_t id) -> std::optional<uint64_t>
    { return id == 4 ? std::optional<uint64_t>{0} : std::nullopt; };
    EXPECT_TRUE(SparkEditor::HasValidPrefabParentChain(4, 1, parent));
    EXPECT_FALSE(SparkEditor::HasValidPrefabParentChain(0, 1, parent));
}

TEST(Wave10EditorDesign_PrefabParentChainRejectsSelfCycle)
{
    const auto parent = [](uint64_t id) -> std::optional<uint64_t> { return id; };
    EXPECT_FALSE(SparkEditor::HasValidPrefabParentChain(4, 1, parent));
}

TEST(Wave10EditorDesign_PrefabParentChainRejectsIndirectCycle)
{
    const auto parent = [](uint64_t id) -> std::optional<uint64_t> { return id == 4 ? 8 : 4; };
    EXPECT_FALSE(SparkEditor::HasValidPrefabParentChain(4, 2, parent));
}

TEST(Wave10EditorDesign_PrefabParentChainRejectsMissingParent)
{
    const auto parent = [](uint64_t id) -> std::optional<uint64_t>
    { return id == 4 ? std::optional<uint64_t>{8} : std::nullopt; };
    EXPECT_FALSE(SparkEditor::HasValidPrefabParentChain(4, 2, parent));
}

TEST(Wave10EditorDesign_PrefabParentChainAcceptsDeepHierarchy)
{
    const auto parent = [](uint64_t id) -> std::optional<uint64_t> { return id - 1; };
    EXPECT_TRUE(SparkEditor::HasValidPrefabParentChain(16, 16, parent));
    EXPECT_FALSE(SparkEditor::HasValidPrefabParentChain(16, 15, parent));
}

TEST(Wave10EditorDesign_PrefabRejectsNonFiniteScalar)
{
    EXPECT_FALSE(SparkEditor::IsFinitePrefabProperty(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(SparkEditor::IsFinitePrefabProperty(std::numeric_limits<double>::infinity()));
    EXPECT_TRUE(SparkEditor::IsFinitePrefabProperty(1.25f));
}

TEST(Wave10EditorDesign_PrefabRejectsNonFiniteTransform)
{
    EXPECT_FALSE(SparkEditor::IsFinitePrefabProperty(DirectX::XMFLOAT3{1, std::numeric_limits<float>::infinity(), 3}));
    EXPECT_FALSE(
        SparkEditor::IsFinitePrefabProperty(DirectX::XMFLOAT4{0, 0, 0, std::numeric_limits<float>::quiet_NaN()}));
    EXPECT_TRUE(SparkEditor::IsFinitePrefabProperty(DirectX::XMFLOAT4{0, 0, 0, 1}));
}

TEST(Wave10EditorDesign_PrefabDuplicateComponentsRejected)
{
    std::string reason;
    const SparkEditor::SerializedComponent transform{"Transform", {{"position", DirectX::XMFLOAT3{1, 2, 3}}}};
    EXPECT_TRUE(SparkEditor::PrefabTextFormat::Validate("Gate", {transform}, reason));
    EXPECT_FALSE(SparkEditor::PrefabTextFormat::Validate("Gate", {transform, transform}, reason));
    EXPECT_FALSE(reason.empty());
}

TEST(Wave10EditorDesign_PrefabInvalidDocumentNeverAccepted)
{
    std::string reason;
    SparkEditor::SerializedComponent light{"Light", {{"intensity", std::numeric_limits<float>::infinity()}}};
    EXPECT_FALSE(SparkEditor::PrefabTextFormat::Validate("Lamp", {light}, reason));
    light.properties["intensity"] = 1.0f;
    EXPECT_FALSE(SparkEditor::PrefabTextFormat::Validate("", {light}, reason));
    light.properties[""] = true;
    EXPECT_FALSE(SparkEditor::PrefabTextFormat::Validate("Lamp", {light}, reason));
    light.properties.erase("");
    EXPECT_TRUE(SparkEditor::PrefabTextFormat::Validate("Lamp", {light}, reason));
    EXPECT_TRUE(reason.empty());
}

TEST(Wave10EditorDesign_PrefabPropertyLimitSharedWithReader)
{
    SparkEditor::SerializedComponent data{"Metadata", {}};
    for (int i = 0; i < SparkEditor::PrefabTextFormat::kMaxPrefabProperties; ++i)
    {
        data.properties.emplace(std::to_string(i), i);
    }
    std::string reason;
    EXPECT_TRUE(SparkEditor::PrefabTextFormat::Validate("Limit", {data}, reason));
    data.properties.emplace("overflow", 1);
    EXPECT_FALSE(SparkEditor::PrefabTextFormat::Validate("Limit", {data}, reason));
}

TEST(Wave10EditorDesign_StreamingBoundsRejectInvalidExtent)
{
    EXPECT_FALSE(SparkEditor::IsValidStreamingBounds({0, 0, 0}, {1, 0, 1}));
    EXPECT_FALSE(SparkEditor::IsValidStreamingBounds({0, 0, 0}, {1, -1, 1}));
    EXPECT_TRUE(SparkEditor::IsValidStreamingBounds({-100, 0, 100}, {20, 10, 20}));
}

TEST(Wave10EditorDesign_StreamingBoundsRejectNonFiniteAndOverflow)
{
    const float maximum = std::numeric_limits<float>::max();
    EXPECT_FALSE(SparkEditor::IsValidStreamingBounds({maximum, 0, 0}, {maximum, 1, 1}));
    EXPECT_FALSE(SparkEditor::IsValidStreamingBounds({std::numeric_limits<float>::quiet_NaN(), 0, 0}, {1, 1, 1}));
    EXPECT_FALSE(SparkEditor::IsValidStreamingBounds({0, 0, 0}, {std::numeric_limits<float>::infinity(), 1, 1}));
}

TEST(Wave10EditorDesign_StreamingTileRejectsInvalidAuthoringData)
{
    SparkEditor::WorldTile tile;
    tile.name = "Forest";
    EXPECT_TRUE(tile.HasValidAuthoringData());
    tile.unloadingDistance = tile.streamingDistance;
    EXPECT_FALSE(tile.HasValidAuthoringData());
    tile.unloadingDistance = 3000;
    tile.lodDistances = {100, 50};
    EXPECT_FALSE(tile.HasValidAuthoringData());
    tile.lodDistances = {100, 500};
    tile.tileCoordinates.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(tile.HasValidAuthoringData());
}

TEST(Wave10EditorDesign_HeightmapDimensionProduct)
{
    size_t count = 0;
    EXPECT_TRUE(SparkEditor::CheckedHeightmapSampleCount(513, 257, count));
    EXPECT_EQ(count, size_t{131841});
}

TEST(Wave10EditorDesign_HeightmapInvalidDimensionsClearOutput)
{
    size_t count = 900;
    EXPECT_FALSE(SparkEditor::CheckedHeightmapSampleCount(-1, 513, count));
    EXPECT_EQ(count, size_t{0});
    EXPECT_FALSE(SparkEditor::CheckedHeightmapSampleCount(513, 0, count));
}

TEST(Wave10EditorDesign_HeightmapOverflowRejected)
{
    size_t count = 0;
    EXPECT_FALSE(SparkEditor::CheckedHeightmapSampleCount((std::numeric_limits<int>::max)(),
                                                          (std::numeric_limits<int>::max)(), count));
    EXPECT_EQ(count, size_t{0});
}

TEST(Wave10EditorDesign_TerrainBrushRejectsNonFinite)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    EXPECT_TRUE(SparkEditor::IsValidTerrainBrushStroke(10.0f, 0.5f, 1.0f, 0.0f, 1.0f, 2.0f));
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(nan, 0.5f, 1.0f, 0.0f, 1.0f, 2.0f));
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(10.0f, inf, 1.0f, 0.0f, 1.0f, 2.0f));
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(10.0f, 0.5f, 1.0f, inf, 1.0f, 2.0f));
}

TEST(Wave10EditorDesign_TerrainBrushRejectsZeroRadiusAndOverflow)
{
    const float maximum = (std::numeric_limits<float>::max)();
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(0.0f, 0.5f, 1.0f, 0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(-1.0f, 0.5f, 1.0f, 0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(SparkEditor::IsValidTerrainBrushStroke(1.0f, maximum, maximum, 0.0f, 0.0f, 0.0f));
}

TEST(Wave10EditorDesign_TerrainCoordinateEdges)
{
    int coordinate = -1;
    EXPECT_TRUE(SparkEditor::TryTerrainCoordinate(-50.0f, 0.0f, 100.0f, 513, coordinate));
    EXPECT_EQ(coordinate, 0);
    EXPECT_TRUE(SparkEditor::TryTerrainCoordinate(50.0f, 0.0f, 100.0f, 513, coordinate));
    EXPECT_EQ(coordinate, 512);
    EXPECT_TRUE(SparkEditor::TryTerrainCoordinate(5.0f, 5.0f, 100.0f, 513, coordinate));
    EXPECT_EQ(coordinate, 256);
}

TEST(Wave10EditorDesign_TerrainCoordinateInvalidAndOutside)
{
    int coordinate = 17;
    EXPECT_FALSE(SparkEditor::TryTerrainCoordinate(-50.01f, 0.0f, 100.0f, 513, coordinate));
    EXPECT_EQ(coordinate, 17);
    EXPECT_FALSE(
        SparkEditor::TryTerrainCoordinate(std::numeric_limits<float>::infinity(), 0.0f, 100.0f, 513, coordinate));
    EXPECT_FALSE(SparkEditor::TryTerrainCoordinate(0.0f, 0.0f, 0.0f, 513, coordinate));
    EXPECT_FALSE(SparkEditor::TryTerrainCoordinate(0.0f, 0.0f, 100.0f, 0, coordinate));
}

TEST(Wave10EditorDesign_DesignerBoundsClamp)
{
    EXPECT_EQ(SparkEditor::ClampDesignerBound(-10.0f), 0.0f);
    EXPECT_EQ(SparkEditor::ClampDesignerBound(std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_EQ(SparkEditor::ClampDesignerBound(std::numeric_limits<float>::infinity()), 0.0f);
    EXPECT_EQ(SparkEditor::ClampDesignerBound(275.5f), 275.5f);
}

TEST(Wave10EditorDesign_DesignerHierarchyValidChain)
{
    SparkEditor::DesignerScreen screen;
    for (uint32_t id = 1; id <= 4; ++id)
    {
        SparkEditor::DesignerWidget widget;
        widget.widgetId = id;
        widget.parentId = id - 1;
        screen.widgets.push_back(widget);
    }
    EXPECT_TRUE(SparkEditor::ValidateDesignerHierarchy(screen));
    screen.widgets.back().parentId = 99;
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
}

TEST(Wave10EditorDesign_DesignerHierarchyCycleAndDuplicate)
{
    SparkEditor::DesignerScreen screen;
    for (uint32_t id = 1; id <= 3; ++id)
    {
        SparkEditor::DesignerWidget widget;
        widget.widgetId = id;
        widget.parentId = id == 1 ? 0 : 1;
        screen.widgets.push_back(widget);
    }
    screen.widgets[1].parentId = 3;
    screen.widgets[2].parentId = 2;
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
    screen.widgets[1].parentId = 1;
    screen.widgets[2].parentId = 1;
    screen.widgets[2].widgetId = 2;
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
}

TEST(Wave10EditorDesign_DesignerHierarchyRootAndEmpty)
{
    SparkEditor::DesignerScreen screen;
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
    screen.widgets.push_back({});
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
    screen.widgets.front().widgetId = 1;
    EXPECT_TRUE(SparkEditor::ValidateDesignerHierarchy(screen));
    screen.widgets.front().parentId = 1;
    EXPECT_FALSE(SparkEditor::ValidateDesignerHierarchy(screen));
}

TEST(Wave10EditorDesign_ProfilerFiniteFrameConversion)
{
    EXPECT_TRUE(std::abs(SparkEditor::FrameMilliseconds(0.016f) - 16.0f) < 0.001f);
    EXPECT_TRUE(std::abs(SparkEditor::FramesPerSecond(16.0f) - 62.5f) < 0.001f);
    EXPECT_EQ(SparkEditor::FrameMilliseconds(-0.1f), 0.0f);
    EXPECT_EQ(SparkEditor::FrameMilliseconds(std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_EQ(SparkEditor::FrameMilliseconds((std::numeric_limits<float>::max)()), 0.0f);
}

TEST(Wave10EditorDesign_ProfilerZeroSamplesAndHistoryCapacity)
{
    EXPECT_EQ(SparkEditor::FramesPerSecond(0.0f), 0.0f);
    EXPECT_EQ(SparkEditor::FramesPerSecond(std::numeric_limits<float>::infinity()), 0.0f);
    EXPECT_EQ(SparkEditor::FramesPerSecond(std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_EQ(SparkEditor::CounterHistoryCapacity(0), size_t{1});
    EXPECT_EQ(SparkEditor::CounterHistoryCapacity(-10), size_t{1});
    EXPECT_EQ(SparkEditor::CounterHistoryCapacity(300), size_t{300});
}

TEST(Wave10EditorDesign_ProfilerHistoryEvictsOldestAfterShrink)
{
    std::vector<float> samples{10.0f, 20.0f, 30.0f};
    SparkEditor::AppendProfilerSample(samples, 2, 40.0f);
    EXPECT_EQ(samples.size(), size_t{2});
    EXPECT_EQ(samples.front(), 30.0f);
    EXPECT_EQ(samples.back(), 40.0f);
    SparkEditor::AppendProfilerSample(samples, 0, 50.0f);
    EXPECT_EQ(samples.size(), size_t{1});
    EXPECT_EQ(samples.front(), 50.0f);
}

TEST(Wave10EditorDesign_ProfilerHistoryAcceptsFirstFrameAtZeroCapacity)
{
    std::vector<std::unique_ptr<int>> frames;
    SparkEditor::AppendProfilerSample(frames, 0, std::make_unique<int>(7));
    EXPECT_TRUE(frames.size() == 1 && frames.front() && *frames.front() == 7);
    SparkEditor::AppendProfilerSample(frames, -1, std::make_unique<int>(9));
    EXPECT_TRUE(frames.size() == 1 && frames.front() && *frames.front() == 9);
}

TEST(Wave10EditorDesign_LauncherCategoryFallback)
{
    SparkLauncher::TemplateEntry entry;
    EXPECT_EQ(SparkLauncher::TemplateCategory(entry), std::string_view("Starter"));
    entry.genre = "Platformer";
    EXPECT_EQ(SparkLauncher::TemplateCategory(entry), std::string_view("Platformer"));
}

TEST(Wave10EditorDesign_LauncherTemplateDiscovery)
{
    SparkLauncher::TemplateEntry entry{"Blank", "Empty World", "Build a tiny landscape", "Adventure", "BlankGame"};
    EXPECT_TRUE(SparkLauncher::TemplateMatchesFilter(entry, "LANDSCAPE"));
    EXPECT_TRUE(SparkLauncher::TemplateMatchesFilter(entry, "adVENture"));
    EXPECT_TRUE(SparkLauncher::TemplateMatchesFilter(entry, "blank"));
    EXPECT_TRUE(SparkLauncher::TemplateMatchesFilter(entry, "PURE sdk"));
    EXPECT_TRUE(SparkLauncher::TemplateMatchesFilter(entry, "BlankGAME"));
    EXPECT_FALSE(SparkLauncher::TemplateMatchesFilter(entry, "racing"));
}

TEST(Wave10EditorDesign_LauncherProjectFilter)
{
    EXPECT_TRUE(SparkLauncher::ProjectMatchesFilter("World", "Experiments/Castle.sparkproject", true, false, "CASTLE"));
    EXPECT_TRUE(SparkLauncher::ProjectMatchesFilter("World", "project.sparkproject", true, false, "wORld"));
    EXPECT_FALSE(SparkLauncher::ProjectMatchesFilter("World", "project.sparkproject", true, false, "town"));
}

TEST(Wave10EditorDesign_LauncherMissingFilter)
{
    EXPECT_TRUE(SparkLauncher::ProjectMatchesFilter("World", "project.sparkproject", false, false, ""));
    EXPECT_FALSE(SparkLauncher::ProjectMatchesFilter("World", "project.sparkproject", false, true, "world"));
    EXPECT_TRUE(SparkLauncher::ProjectMatchesFilter("World", "project.sparkproject", true, true, "world"));
}

TEST(Wave10EditorDesign_LauncherEmptyNavigation)
{
    SparkLauncher::GalleryNavigation navigation;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Down, 0));
    EXPECT_EQ(navigation.selected, -1);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 0));
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Up, 0));
    EXPECT_EQ(navigation.selected, -1);
}

TEST(Wave10EditorDesign_LauncherKeyboardSelection)
{
    SparkLauncher::GalleryNavigation navigation;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Down, 3));
    EXPECT_EQ(navigation.selected, 0);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Down, 3));
    EXPECT_EQ(navigation.selected, 1);
    EXPECT_TRUE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 3));
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Up, 3));
    EXPECT_EQ(navigation.selected, 0);
}

TEST(Wave10EditorDesign_LauncherNavigationBoundaries)
{
    SparkLauncher::GalleryNavigation navigation;
    navigation.selected = 2;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Down, 3));
    EXPECT_EQ(navigation.selected, 2);
    navigation.selected = 0;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Up, 3));
    EXPECT_EQ(navigation.selected, 0);
}

TEST(Wave10EditorDesign_LauncherNavigationAfterRefresh)
{
    SparkLauncher::GalleryNavigation navigation;
    navigation.selected = 8;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 2));
    EXPECT_EQ(navigation.selected, 1);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 0));
    EXPECT_EQ(navigation.selected, -1);
}

TEST(Wave10EditorDesign_LauncherEscapeAndSearchFocus)
{
    SparkLauncher::GalleryNavigation navigation;
    navigation.selected = 1;
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::FocusSearch, 0));
    EXPECT_TRUE(navigation.focusSearch);
    EXPECT_EQ(navigation.selected, 1);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Cancel, 2));
    EXPECT_FALSE(navigation.focusSearch);
    EXPECT_EQ(navigation.selected, -1);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 2));
}

TEST(Wave10EditorDesign_LauncherInvalidNavigationIndex)
{
    SparkLauncher::GalleryNavigation navigation;
    navigation.selected = std::numeric_limits<int>::min();
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Activate, 9));
    EXPECT_EQ(navigation.selected, -1);
    EXPECT_FALSE(navigation.Apply(SparkLauncher::GalleryCommand::Down, std::numeric_limits<std::size_t>::max()));
    EXPECT_EQ(navigation.selected, 0);
}

TEST(Wave10EditorDesign_StreamingReadRejectsShortAndInvalidSizes)
{
    const std::streamoff invalidSizes[] = {-1, 0, 2, 4, 64 * 1024 * 1024 + 1};
    for (const auto size : invalidSizes)
    {
        std::istringstream input("abc");
        std::vector<uint8_t> bytes{9, 8};
        EXPECT_FALSE(SparkEditor::ReadStreamingTileBytes(input, size, bytes));
        ASSERT_EQ(bytes.size(), size_t{2});
        EXPECT_EQ(bytes.front(), uint8_t{9});
    }
    std::istringstream input("abc");
    std::vector<uint8_t> bytes{9, 8};
    ASSERT_TRUE(SparkEditor::ReadStreamingTileBytes(input, 3, bytes));
    ASSERT_EQ(bytes.size(), size_t{3});
    EXPECT_EQ(bytes.front(), uint8_t{'a'});
    EXPECT_EQ(bytes.back(), uint8_t{'c'});
    std::istringstream empty;
    ASSERT_TRUE(SparkEditor::ReadStreamingTileBytes(empty, 0, bytes));
    EXPECT_TRUE(bytes.empty());
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    namespace TerrainFormat = Spark::Graphics::SparkTerrain;

    class Wave10ScratchDirectory
    {
      public:
        Wave10ScratchDirectory()
        {
            static std::atomic<unsigned> sequence{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = std::filesystem::temp_directory_path() /
                   ("spark_w10_authoring_" + std::to_string(tick) + "_" + std::to_string(++sequence));
            ASSERT_TRUE(std::filesystem::create_directory(path));
        }

        ~Wave10ScratchDirectory()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }

        std::string File(const char* name) const { return (path / name).string(); }

        std::filesystem::path path;
    };

    std::vector<char> ReadWave10Bytes(const std::string& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.is_open());
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    void WriteWave10Bytes(const std::string& path, const std::vector<char>& bytes)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }

    void PrepareWave10Terrain(SparkEditor::TerrainEditor& editor)
    {
        editor.CreateNewTerrain(32.0f, 4);
        auto* terrain = editor.GetCurrentTerrain();
        ASSERT_TRUE(terrain != nullptr);
        terrain->splatmapResolution = 2;
        terrain->splatmaps.assign(16, 0);
        terrain->detailMeshes.push_back(std::make_unique<SparkEditor::TerrainDetailMesh>());
        terrain->detailInstances.push_back({XMFLOAT3{1.0f, 2.0f, 3.0f}});
    }

    void ConfigureWave10Streaming(SparkEditor::LevelStreamingSystem& streaming, bool predictive = false)
    {
        ASSERT_TRUE(streaming.Initialize());
        SparkEditor::WorldCompositionSettings settings;
        settings.maxConcurrentLoads = 1;
        settings.loadInBackground = false;
        settings.enablePredictiveStreaming = predictive;
        settings.enableMemoryPressureUnloading = false;
        streaming.SetWorldSettings(settings);
    }

    void AddWave10Tile(SparkEditor::LevelStreamingSystem& streaming, const std::string& name, int priority,
                       bool alwaysLoaded = false)
    {
        SparkEditor::WorldTile tile;
        tile.name = name;
        tile.worldSize = {10.0f, 10.0f, 10.0f};
        tile.priority = priority;
        tile.alwaysLoaded = alwaysLoaded;
        ASSERT_TRUE(streaming.AddTile(std::move(tile)));
    }

    struct Wave10TerrainOffsets
    {
        std::vector<size_t> finiteFloats;
        size_t lodLevels = 0;
        size_t width = 0;
        size_t height = 0;
        size_t scale = 0;
        size_t positionY = 0;
        size_t firstHeight = 0;
    };

    // Discover offsets by reading an actual editor save with the canonical SparkTerrain reader.
    Wave10TerrainOffsets GetWave10TerrainOffsets(const std::string& path)
    {
        std::ifstream input(path, std::ios::binary);
        TerrainFormat::Reader reader(input);
        Wave10TerrainOffsets offsets;
        uint32_t word = 0;
        int32_t integer = 0;
        uint8_t byte = 0;
        std::string text;
        const auto cursor = [&]() { return static_cast<size_t>(input.tellg()); };
        const auto readFloat = [&]()
        {
            offsets.finiteFloats.push_back(cursor());
            float value = 0.0f;
            ASSERT_TRUE(reader.ReadF32(value));
        };
        reader.ReadU32(word);
        reader.ReadU32(word);
        reader.ReadString(text);
        readFloat(); // Size
        readFloat(); // Position X
        offsets.positionY = cursor();
        readFloat();
        readFloat();
        offsets.lodLevels = cursor();
        reader.ReadI32(integer);
        readFloat(); // LOD bias
        reader.ReadU8(byte);
        offsets.width = cursor();
        reader.ReadI32(integer);
        ASSERT_EQ(integer, 4);
        offsets.height = cursor();
        reader.ReadI32(integer);
        ASSERT_EQ(integer, 4);
        offsets.scale = cursor();
        readFloat();
        readFloat();
        readFloat();
        offsets.firstHeight = cursor();
        float heights[16];
        reader.ReadBytes(heights, sizeof(heights));

        // PrepareWave10Terrain writes one layer, a 2x2 RGBA splatmap and one detail mesh with one instance.
        reader.ReadU32(word);
        ASSERT_EQ(word, 1u);
        for (int i = 0; i < 4; ++i)
        {
            reader.ReadString(text);
        }
        for (int i = 0; i < 8; ++i)
        {
            readFloat();
        }
        reader.ReadI32(integer);
        ASSERT_EQ(integer, 2);
        uint8_t splatmap[16];
        reader.ReadBytes(splatmap, sizeof(splatmap));
        reader.ReadU32(word);
        ASSERT_EQ(word, 1u);
        for (int i = 0; i < 3; ++i)
        {
            reader.ReadString(text);
        }
        readFloat(); // Density
        readFloat(); // View distance
        reader.ReadU32(word);
        ASSERT_EQ(word, 1u);
        for (int i = 0; i < 3; ++i)
        {
            readFloat();
        }
        ASSERT_FALSE(reader.Failed());
        return offsets;
    }

    template <typename T> void PatchWave10Scalar(std::vector<char>& bytes, size_t offset, T value)
    {
        ASSERT_TRUE(offset <= bytes.size() && sizeof(value) <= bytes.size() - offset);
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }
} // namespace

TEST(Wave10EditorDesign_StreamingFileReadPublishesExactBytesAndRetries)
{
    Wave10ScratchDirectory scratch;
    SparkEditor::LevelStreamingSystem streaming;
    AddWave10Tile(streaming, "file", 0);
    auto* tile = streaming.GetTile("file");
    ASSERT_TRUE(tile != nullptr);
    tile->filePath = scratch.File("tile.scene");
    EXPECT_FALSE(streaming.ForceLoadTile("file"));
    EXPECT_TRUE(tile->state == SparkEditor::StreamingState::FAILED);
    EXPECT_TRUE(tile->loadedData.empty());
    EXPECT_EQ(tile->memoryUsage, size_t{0});
    EXPECT_EQ(tile->loadingProgress, 0.0f);
    EXPECT_FALSE(tile->errorMessage.empty());
    EXPECT_EQ(streaming.GetStreamingStatistics().failedLoads, 1);
    WriteWave10Bytes(tile->filePath, {'a', '\0', 'b', '\xff'});
    ASSERT_TRUE(streaming.ForceLoadTile("file"));
    EXPECT_TRUE(tile->state == SparkEditor::StreamingState::LOADED);
    ASSERT_EQ(tile->loadedData.size(), size_t{4});
    EXPECT_EQ(tile->loadedData[1], uint8_t{0});
    EXPECT_EQ(tile->loadedData[3], uint8_t{255});
    EXPECT_EQ(tile->memoryUsage, size_t{4});
    EXPECT_EQ(tile->loadingProgress, 1.0f);
    EXPECT_TRUE(tile->errorMessage.empty());
    ASSERT_TRUE(streaming.ForceUnloadTile("file"));
    EXPECT_TRUE(tile->loadedData.empty());
}

TEST(Wave10EditorDesign_StreamingRejectsSymlinkToReadableTile)
{
    Wave10ScratchDirectory scratch;
    const auto target = scratch.File("real.scene");
    const auto link = scratch.File("link.scene");
    WriteWave10Bytes(target, {'x'});
    std::error_code error;
    std::filesystem::create_symlink(target, link, error);
#ifdef _WIN32
    if (error.value() == ERROR_PRIVILEGE_NOT_HELD)
    {
        SKIP_TEST("File symlinks unavailable on this host");
    }
#endif
    ASSERT_FALSE(error);
    SparkEditor::LevelStreamingSystem streaming;
    AddWave10Tile(streaming, "link", 0);
    auto* tile = streaming.GetTile("link");
    tile->filePath = link;
    EXPECT_FALSE(streaming.ForceLoadTile("link"));
    EXPECT_TRUE(tile->state == SparkEditor::StreamingState::FAILED);
    EXPECT_TRUE(tile->loadedData.empty());
}

TEST(Wave10EditorDesign_StreamingRejectsDirectoriesAndOversizedFiles)
{
    Wave10ScratchDirectory scratch;
    const std::string oversized = scratch.File("oversized.scene");
    WriteWave10Bytes(oversized, {'x'});
    constexpr auto oversizedBytes = 64u * 1024u * 1024u + 1u;
    {
        // Only growing the fixture exceeds the sanitizer wrapper's 16 MiB soft limit.
        const SparkTestFixtures::ScopedUnboundedFileSize fileSizeLimit;
        std::filesystem::resize_file(oversized, oversizedBytes);
    }
    ASSERT_EQ(std::filesystem::file_size(oversized), oversizedBytes);
    for (const auto& path : {scratch.path.string(), oversized})
    {
        SparkEditor::LevelStreamingSystem streaming;
        AddWave10Tile(streaming, "rejected", 0);
        auto* tile = streaming.GetTile("rejected");
        ASSERT_TRUE(tile != nullptr);
        tile->filePath = path;
        EXPECT_FALSE(streaming.ForceLoadTile("rejected"));
        EXPECT_TRUE(tile->state == SparkEditor::StreamingState::FAILED);
        EXPECT_TRUE(tile->loadedData.empty());
        EXPECT_EQ(tile->memoryUsage, size_t{0});
        EXPECT_EQ(tile->loadingProgress, 0.0f);
    }
}

TEST(Wave10EditorDesign_StreamingRejectsOverflowingMemoryEstimate)
{
    SparkEditor::LevelStreamingSystem streaming;
    SparkEditor::WorldTile huge;
    huge.name = "huge";
    huge.worldSize = {1.0e20f, 100.0f, 1.0e20f};
    ASSERT_TRUE(streaming.AddTile(std::move(huge)));
    EXPECT_FALSE(streaming.ForceLoadTile("huge"));
    auto* tile = streaming.GetTile("huge");
    ASSERT_TRUE(tile != nullptr);
    EXPECT_TRUE(tile->state == SparkEditor::StreamingState::FAILED);
    EXPECT_EQ(tile->memoryUsage, size_t{0});
    EXPECT_TRUE(tile->loadedData.empty());
    // Exactly 2^digits bytes, the first integer beyond size_t, remains finite even as a float.
    tile->worldSize = {std::ldexp(1.0f, std::numeric_limits<size_t>::digits - 2), 1.0f, 1.0f};
    EXPECT_FALSE(streaming.ForceLoadTile("huge"));
    AddWave10Tile(streaming, "ordinary", 0);
    ASSERT_TRUE(streaming.ForceLoadTile("ordinary"));
    EXPECT_EQ(streaming.GetTile("ordinary")->memoryUsage, size_t{400});
}

TEST(Wave10EditorDesign_StreamingAlwaysLoadedPrioritySaturates)
{
    SparkEditor::LevelStreamingSystem streaming;
    ConfigureWave10Streaming(streaming);
    AddWave10Tile(streaming, "essential", (std::numeric_limits<int>::max)(), true);
    AddWave10Tile(streaming, "ordinary", 10);
    streaming.Update(0.016f);
    EXPECT_TRUE(streaming.GetTile("essential")->state == SparkEditor::StreamingState::LOADED);
    EXPECT_TRUE(streaming.GetTile("ordinary")->state == SparkEditor::StreamingState::UNLOADED);
}

TEST(Wave10EditorDesign_StreamingDistancePrioritySaturates)
{
    SparkEditor::LevelStreamingSystem streaming;
    ConfigureWave10Streaming(streaming);
    AddWave10Tile(streaming, "maximum", (std::numeric_limits<int>::max)());
    AddWave10Tile(streaming, "ordinary", 10);
    streaming.Update(0.016f);
    EXPECT_TRUE(streaming.GetTile("maximum")->state == SparkEditor::StreamingState::LOADED);
    EXPECT_TRUE(streaming.GetTile("ordinary")->state == SparkEditor::StreamingState::UNLOADED);
}

TEST(Wave10EditorDesign_StreamingPredictiveMinimumDoesNotWrap)
{
    SparkEditor::LevelStreamingSystem streaming;
    ConfigureWave10Streaming(streaming, true);
    AddWave10Tile(streaming, "minimum", (std::numeric_limits<int>::min)());
    AddWave10Tile(streaming, "ordinary", 50);
    for (const char* name : {"minimum", "ordinary"})
    {
        auto* tile = streaming.GetTile(name);
        tile->worldPosition = {20000.0f, 0.0f, 0.0f};
        tile->streamingDistance = 50.0f;
        tile->unloadingDistance = 100.0f;
    }
    SparkEditor::StreamingViewer viewer;
    viewer.velocity = {10000.0f, 0.0f, 0.0f};
    streaming.SetStreamingViewer(viewer);
    streaming.Update(0.016f);
    EXPECT_TRUE(streaming.GetTile("ordinary")->state == SparkEditor::StreamingState::LOADED);
    EXPECT_TRUE(streaming.GetTile("minimum")->state == SparkEditor::StreamingState::UNLOADED);
}

TEST(Wave10EditorDesign_StreamingNonFiniteCenterDistanceHasNoBonus)
{
    SparkEditor::LevelStreamingSystem streaming;
    ConfigureWave10Streaming(streaming);
    AddWave10Tile(streaming, "tall", 110);
    AddWave10Tile(streaming, "near", 20);
    auto* tall = streaming.GetTile("tall");
    tall->worldPosition.y = 1.0e20f;
    tall->worldSize.y = 2.0e20f;
    // The viewer touches both bounds, but squaring the distance to the tall tile's center overflows.
    ASSERT_FALSE(std::isfinite(tall->GetDistanceToCenter({0, 0, 0})));
    streaming.Update(0.016f);
    EXPECT_TRUE(streaming.GetTile("near")->state == SparkEditor::StreamingState::LOADED);
    EXPECT_TRUE(tall->state == SparkEditor::StreamingState::UNLOADED);
}

TEST(Wave10EditorDesign_TerrainInvalidSavePreservesExistingFile)
{
    Wave10ScratchDirectory scratch;
    const std::string path = scratch.File("existing.sparkterrain");
    SparkEditor::TerrainEditor editor;
    PrepareWave10Terrain(editor);
    ASSERT_TRUE(editor.SaveTerrain(path));
    const auto original = ReadWave10Bytes(path);
    auto* terrain = editor.GetCurrentTerrain();
    auto* layer = terrain->textureLayers.front().get();
    auto* mesh = terrain->detailMeshes.front().get();
    const std::vector<float*> fields{&terrain->position.x,
                                     &terrain->position.y,
                                     &terrain->position.z,
                                     &terrain->lodBias,
                                     &layer->tiling.x,
                                     &layer->tiling.y,
                                     &layer->offset.x,
                                     &layer->offset.y,
                                     &layer->opacity,
                                     &layer->metallic,
                                     &layer->roughness,
                                     &layer->normalStrength,
                                     &layer->minHeight,
                                     &layer->maxHeight,
                                     &layer->minSlope,
                                     &layer->maxSlope,
                                     &layer->placementStrength,
                                     &mesh->density,
                                     &mesh->viewDistance,
                                     &mesh->scaleRange.x,
                                     &mesh->scaleRange.y,
                                     &mesh->rotationRange.x,
                                     &mesh->rotationRange.y,
                                     &mesh->minHeight,
                                     &mesh->maxHeight,
                                     &mesh->minSlope,
                                     &mesh->maxSlope,
                                     &terrain->detailInstances.front().front().x,
                                     &terrain->detailInstances.front().front().y,
                                     &terrain->detailInstances.front().front().z};
    for (float* field : fields)
    {
        const float old = *field;
        *field = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(editor.SaveTerrain(path));
        EXPECT_TRUE(ReadWave10Bytes(path) == original);
        *field = old;
    }
    for (const int levels : {TerrainFormat::kMinLodLevels - 1, TerrainFormat::kMaxLodLevels + 1})
    {
        terrain->lodLevels = levels;
        EXPECT_FALSE(editor.SaveTerrain(path));
        EXPECT_TRUE(ReadWave10Bytes(path) == original);
    }
    terrain->lodLevels = 4;
    terrain->heightmap.width = 2;
    terrain->heightmap.height = 8;
    EXPECT_FALSE(editor.SaveTerrain(path));
    EXPECT_TRUE(ReadWave10Bytes(path) == original);
}

TEST(Wave10EditorDesign_TerrainSaveRejectsFiniteHeightArithmeticOverflow)
{
    Wave10ScratchDirectory scratch;
    const std::string path = scratch.File("existing.sparkterrain");
    SparkEditor::TerrainEditor editor;
    PrepareWave10Terrain(editor);
    ASSERT_TRUE(editor.SaveTerrain(path));
    const auto original = ReadWave10Bytes(path);
    auto* terrain = editor.GetCurrentTerrain();
    terrain->heightmap.heights.front() = (std::numeric_limits<float>::max)();
    terrain->heightmap.scale = 2.0f;
    EXPECT_FALSE(editor.SaveTerrain(path));
    EXPECT_TRUE(ReadWave10Bytes(path) == original);
    terrain->heightmap.scale = 1.0f;
    terrain->position.y = (std::numeric_limits<float>::max)();
    EXPECT_FALSE(editor.SaveTerrain(path));
    EXPECT_TRUE(ReadWave10Bytes(path) == original);
}

TEST(Wave10EditorDesign_TerrainLoadRejectsNonFiniteFieldsWithoutReplacingCurrent)
{
    Wave10ScratchDirectory scratch;
    const std::string valid = scratch.File("valid.sparkterrain");
    const std::string invalid = scratch.File("invalid.sparkterrain");
    SparkEditor::TerrainEditor editor;
    PrepareWave10Terrain(editor);
    ASSERT_TRUE(editor.SaveTerrain(valid));
    const auto original = ReadWave10Bytes(valid);
    const auto offsets = GetWave10TerrainOffsets(valid);
    auto* current = editor.GetCurrentTerrain();
    for (const size_t offset : offsets.finiteFloats)
    {
        auto bytes = original;
        PatchWave10Scalar(bytes, offset, std::numeric_limits<float>::infinity());
        WriteWave10Bytes(invalid, bytes);
        EXPECT_FALSE(editor.LoadTerrain(invalid));
        EXPECT_TRUE(editor.GetCurrentTerrain() == current);
        EXPECT_EQ(editor.GetTerrainFilePath(), valid);
    }
}

TEST(Wave10EditorDesign_TerrainLoadRejectsLodShapeAndFiniteHeightOverflow)
{
    Wave10ScratchDirectory scratch;
    const std::string valid = scratch.File("valid.sparkterrain");
    const std::string invalid = scratch.File("invalid.sparkterrain");
    SparkEditor::TerrainEditor editor;
    PrepareWave10Terrain(editor);
    ASSERT_TRUE(editor.SaveTerrain(valid));
    const auto original = ReadWave10Bytes(valid);
    const auto offsets = GetWave10TerrainOffsets(valid);
    auto* current = editor.GetCurrentTerrain();
    for (int variant = 0; variant < 5; ++variant)
    {
        auto bytes = original;
        if (variant < 2)
        {
            PatchWave10Scalar(bytes, offsets.lodLevels,
                              variant == 0 ? TerrainFormat::kMinLodLevels - 1 : TerrainFormat::kMaxLodLevels + 1);
        }
        else if (variant == 2)
        {
            PatchWave10Scalar(bytes, offsets.width, int32_t{2});
            PatchWave10Scalar(bytes, offsets.height, int32_t{8});
        }
        else
        {
            PatchWave10Scalar(bytes, offsets.firstHeight, (std::numeric_limits<float>::max)());
            if (variant == 3)
            {
                PatchWave10Scalar(bytes, offsets.scale, 2.0f);
            }
            else
            {
                PatchWave10Scalar(bytes, offsets.positionY, (std::numeric_limits<float>::max)());
            }
        }
        WriteWave10Bytes(invalid, bytes);
        EXPECT_FALSE(editor.LoadTerrain(invalid));
        EXPECT_TRUE(editor.GetCurrentTerrain() == current);
        EXPECT_EQ(editor.GetTerrainFilePath(), valid);
    }
}

TEST(Wave10EditorDesign_TerrainLodBoundsRemainRuntimeReadable)
{
    Wave10ScratchDirectory scratch;
    const std::string path = scratch.File("boundary.sparkterrain");
    SparkEditor::TerrainEditor writer;
    PrepareWave10Terrain(writer);
    for (const int levels : {TerrainFormat::kMinLodLevels, TerrainFormat::kMaxLodLevels})
    {
        writer.GetCurrentTerrain()->lodLevels = levels;
        ASSERT_TRUE(writer.SaveTerrain(path));
        std::ifstream input(path, std::ios::binary);
        TerrainFormat::RuntimeTerrain runtime;
        std::string error;
        ASSERT_TRUE(TerrainFormat::DecodeRuntime(input, runtime, error));
        EXPECT_EQ(runtime.lodLevels, levels);
        EXPECT_EQ(runtime.resolution, 4);
        SparkEditor::TerrainEditor reader;
        ASSERT_TRUE(reader.LoadTerrain(path));
        EXPECT_EQ(reader.GetCurrentTerrain()->lodLevels, levels);
    }
}

TEST(Wave10EditorDesign_TerrainDegenerateToolsPreserveSplatmapAndReturnUpNormal)
{
    SparkEditor::TerrainEditor editor;
    const XMFLOAT3 absentNormal = editor.CalculateTerrainNormal(0, 0);
    EXPECT_EQ(absentNormal.y, 1.0f);
    PrepareWave10Terrain(editor);
    editor.GetCurrentTerrain()->textureLayers.front()->useAutoPlacement = true;
    editor.AutoGenerateTexturePlacement(0);
    EXPECT_EQ(editor.GetCurrentTerrain()->splatmaps.front(), uint8_t{255});
    const XMFLOAT3 flatNormal = editor.CalculateTerrainNormal(0, 0);
    EXPECT_EQ(flatNormal.x, 0.0f);
    EXPECT_EQ(flatNormal.y, 1.0f);
    EXPECT_EQ(flatNormal.z, 0.0f);
    struct InvalidGeometry
    {
        int width;
        int height;
        size_t samples;
        float size;
    };
    const InvalidGeometry cases[] = {{1, 16, 16, 32.0f},
                                     {16, 1, 16, 32.0f},
                                     {4, 4, 15, 32.0f},
                                     {4, 4, 16, 0.0f},
                                     {4, 4, 16, -32.0f},
                                     {4, 4, 16, std::numeric_limits<float>::infinity()},
                                     {4, 4, 16, std::numeric_limits<float>::quiet_NaN()}};
    for (const auto& geometry : cases)
    {
        PrepareWave10Terrain(editor);
        auto* terrain = editor.GetCurrentTerrain();
        terrain->textureLayers.front()->useAutoPlacement = true;
        terrain->size = geometry.size;
        terrain->heightmap.width = geometry.width;
        terrain->heightmap.height = geometry.height;
        terrain->heightmap.heights.resize(geometry.samples);
        terrain->heightmap.heights[1] = 20.0f;
        terrain->heightmap.heights[4] = 10.0f;
        const auto original = terrain->splatmaps;
        editor.AutoGenerateTexturePlacement(0);
        EXPECT_TRUE(terrain->splatmaps == original);
        const XMFLOAT3 normal = editor.CalculateTerrainNormal(0, 0);
        EXPECT_EQ(normal.x, 0.0f);
        EXPECT_EQ(normal.y, 1.0f);
        EXPECT_EQ(normal.z, 0.0f);
    }
}
#endif
