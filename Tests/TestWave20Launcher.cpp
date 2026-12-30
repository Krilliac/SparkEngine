/// @file TestWave20Launcher.cpp
/// Packaged screenshot contracts, lifetime, card layout and the scene map switch.
#include "TestFramework.h"
#include "Core/ProjectManager.h"
#include "Fixtures/ScopedEditorProfile.h"
#include "../SparkLauncher/src/LauncherTemplateCaptures.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../SparkLauncher/src/LauncherTemplateGrid.h"
#include <imgui_internal.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace Art = SparkLauncher::Captures;
    namespace fs = std::filesystem;

    struct CaptureFiles
    {
        SparkEditor::Testing::IsolatedProjectManager profile;
        fs::path executable = profile.ProfileDirectory() / "bin" / "SparkLauncher";
        fs::path assets = executable.parent_path() / "Assets" / "Engine" / "TemplatePreviews";

        CaptureFiles() { fs::create_directories(assets); }

        void Write(std::string_view key, const std::string& contents) const
        {
            std::ofstream out(assets / (std::string(key) + ".rgba"), std::ios::binary);
            ASSERT_TRUE(out.write(contents.data(), static_cast<std::streamsize>(contents.size())));
            out.close();
            ASSERT_TRUE(out.good());
        }
    };
} // namespace

TEST(Wave20Launcher_OnlyShippedFolderKeysCanSelectAnImageAndSpacedTitlesRemainSearchable)
{
    namespace L = SparkLauncher;
    constexpr std::array<std::string_view, 10> expected{
        "Blank3D",          "Cinematic",     "EmptyProject", "FPSStarter",         "MMOStarter",
        "MultiplayerArena", "PlatformerKit", "RPGStarter",   "ThirdPersonStarter", "TopDownStarter"};
    EXPECT_EQ(L::kBuiltinTemplates.size(), expected.size());
    for (const auto key : expected)
    {
        const auto index = L::BuiltinTemplateIndex(key);
        ASSERT_TRUE(index < L::kBuiltinTemplates.size());
        const auto entry = L::ReadTemplateEntry(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / std::string(key));
        ASSERT_TRUE(entry.has_value());
        EXPECT_EQ(entry->directoryName, std::string(key));
        const auto title = L::TemplateTitle(*entry);
        EXPECT_TRUE(title.find(' ') != std::string_view::npos);
        EXPECT_TRUE(L::TemplateMatchesFilter(*entry, title));
        EXPECT_TRUE(L::TemplateMatchesFilter(*entry, key));
    }
    L::TemplateEntry custom{"FPSStarter", "My Training Room", "", "", ""};
    EXPECT_EQ(L::TemplateTitle(custom), std::string_view("My Training Room"));
    custom.displayName = custom.directoryName;
    EXPECT_TRUE(L::TemplateMatchesFilter(custom, "fps starter"));
    EXPECT_EQ(custom.directoryName, std::string("FPSStarter"));
}

TEST(Wave22Integration_CinematicTitleAndPackageFindTheSameCachedCapture)
{
    namespace L = SparkLauncher;
    const auto entry = L::ReadTemplateEntry(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "Cinematic");
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->gameModule, std::string("Cinematic"));
    // A matching thumbnail must also point at the package the editor will copy.
    const auto* descriptor =
        SparkEditor::ProjectManager::FindProjectTemplateDescriptor(SparkEditor::ProjectTemplate::Cinematic);
    ASSERT_TRUE(descriptor != nullptr);
    EXPECT_TRUE(descriptor->packageDirectory == entry->directoryName);
    EXPECT_TRUE(descriptor->genre == entry->genre);
    EXPECT_TRUE(fs::is_regular_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / entry->directoryName /
                                    descriptor->defaultScene));
    EXPECT_EQ(L::TemplateTitle(*entry), std::string_view("Skyrail Express"));
    EXPECT_TRUE(L::TemplateMatchesFilter(*entry, "SKYRAIL"));
    EXPECT_TRUE(L::TemplateMatchesFilter(*entry, "cinematic"));
    EXPECT_TRUE(L::TemplateMatchesFilter(*entry, "tracking camera"));
    EXPECT_FALSE(L::TemplateMatchesFilter(*entry, "first-person"));

    CaptureFiles files;
    const std::string pixels(Art::kByteCount, 'x');
    files.Write("Cinematic", pixels);
    Art::Cache<unsigned> cache;
    unsigned uploads = 0;
    const auto locate = [&] { return files.executable; };
    const auto upload = [&](std::string_view input)
    {
        EXPECT_TRUE(input == std::string_view(pixels));
        return ++uploads;
    };
    EXPECT_EQ(cache.Get(entry->directoryName, locate, upload), 1u);
    EXPECT_EQ(cache.Get(entry->gameModule, locate, upload), 1u);
    EXPECT_EQ(cache.Get(L::TemplateTitle(*entry), locate, upload), 0u);
    EXPECT_EQ(uploads, 1u);
    unsigned retired = 0;
    cache.Reset([&](unsigned id) { retired += id; });
    EXPECT_EQ(retired, 1u);
}

TEST(Wave20Launcher_RejectsUnknownKeysWithoutConsultingAnyFilesystemLocation)
{
    Art::Cache<unsigned> cache;
    int lookups = 0, uploads = 0;
    const auto locate = [&]
    {
        ++lookups;
        return fs::path{};
    };
    const auto upload = [&](std::string_view)
    {
        ++uploads;
        return 3u;
    };
    const std::string embedded("FPSStarter\0ignored", 18);
    const std::vector<std::string_view> unknown{"",           "FPS Starter",     "fpsstarter", "ThirdPerson",
                                                "MyTemplate", "RPGStarter.rgba", "../Blank3D", "x\\Blank3D",
                                                embedded};
    for (const auto key : unknown)
    {
        EXPECT_EQ(cache.Get(key, locate, upload), 0u);
    }
    EXPECT_EQ(lookups, 0);
    EXPECT_EQ(cache.Get("Blank3D", locate, upload), 0u);
    EXPECT_EQ(cache.Get("EmptyProject", [] { return fs::path("local/SparkLauncher"); }, upload), 0u);
    EXPECT_EQ(lookups, 1);
    EXPECT_EQ(uploads, 0);
}

TEST(Wave20Launcher_RequiresExactlyOnePackedImageAndIgnoresMalformedOrAbsentFiles)
{
    CaptureFiles files;
    static_assert(Art::kWidth == 352 && Art::kHeight == 192 && Art::kPitch == 1408 && Art::kByteCount == 270336);
    files.Write("Blank3D", "");
    files.Write("EmptyProject", std::string(Art::kByteCount - 1, 'x'));
    files.Write("RPGStarter", std::string(Art::kByteCount + 1, 'x'));
    ASSERT_TRUE(fs::create_directory(files.assets / "PlatformerKit.rgba"));
    Art::Cache<unsigned> cache;
    int uploads = 0;
    for (auto key : {"Blank3D", "EmptyProject", "RPGStarter", "PlatformerKit", "MultiplayerArena"})
    {
        EXPECT_EQ(cache.Get(
                      key, [&] { return files.executable; },
                      [&](std::string_view)
                      {
                          ++uploads;
                          return 1u;
                      }),
                  0u);
    }
    EXPECT_EQ(uploads, 0);
}

TEST(Wave20Launcher_UploadIsByteExactLazyAndResourcesRetireOncePerSession)
{
    CaptureFiles files;
    std::string rgba(Art::kByteCount, '\0');
    rgba.front() = static_cast<char>(0xf1);
    rgba[Art::kPitch + 1] = static_cast<char>(0xc2);
    rgba[Art::kByteCount - 2] = static_cast<char>(0x8a);
    rgba.back() = static_cast<char>(0xff);
    files.Write("MMOStarter", rgba);
    files.Write("FPSStarter", rgba);
    files.Write("TopDownStarter", rgba);
    Art::Cache<unsigned> cache;
    unsigned visits = 0, uploads = 0;
    std::vector<unsigned> released;
    const auto locate = [&]
    {
        ++visits;
        return files.executable;
    };
    const auto upload = [&](std::string_view bytes)
    {
        EXPECT_TRUE(bytes == std::string_view(rgba));
        ++uploads;
        return uploads == 2 ? 0u : uploads;
    };
    const auto release = [&](unsigned id) { released.push_back(id); };
    EXPECT_EQ(cache.Get("MMOStarter", locate, upload), 1u);
    EXPECT_EQ(cache.Get("MMOStarter", locate, upload), 1u);
    EXPECT_EQ(uploads, 1u);
    EXPECT_EQ(cache.Get("FPSStarter", locate, upload), 0u);
    EXPECT_EQ(cache.Get("FPSStarter", locate, upload), 0u);
    EXPECT_EQ(cache.Get("TopDownStarter", locate, upload), 3u);
    EXPECT_EQ(cache.Get("Blank3D", locate, upload), 0u);
    files.Write("Blank3D", rgba);
    EXPECT_EQ(cache.Get("Blank3D", locate, upload), 0u);
    EXPECT_EQ(visits, 4u);
    EXPECT_EQ(uploads, 3u);
    cache.Reset(release);
    cache.Reset(release);
    std::sort(released.begin(), released.end());
    EXPECT_TRUE((released == std::vector<unsigned>{1u, 3u}));
    EXPECT_EQ(cache.Get("Blank3D", locate, upload), 4u);
    EXPECT_EQ(cache.Get("FPSStarter", locate, upload), 5u);
    cache.Reset(release);
    EXPECT_EQ(released.size(), std::size_t{4});
}

TEST(Wave20Launcher_FitPreservesTheWholeFrameAcrossWideAndTallSlots)
{
    for (float width : {92.f, 216.f, 352.f, 477.f})
    {
        for (float height : {56.f, 123.f, 192.f, 369.f})
        {
            const auto r = Art::Fit(width, height);
            EXPECT_NEAR(r.width / r.height, 352.f / 192.f, .0001f);
            EXPECT_NEAR(r.x * 2 + r.width, width, .001f);
            EXPECT_NEAR(r.y * 2 + r.height, height, .001f);
            EXPECT_TRUE(r.width <= width + .001f && r.height <= height + .001f);
            EXPECT_TRUE(std::abs(width - r.width) < .001f || std::abs(height - r.height) < .001f);
        }
    }
    EXPECT_EQ(Art::Fit(0, 200).width, 0.f);
    EXPECT_EQ(Art::Fit(210, std::numeric_limits<float>::infinity()).height, 0.f);
    EXPECT_EQ(Art::Fit(std::numeric_limits<float>::quiet_NaN(), 120).width, 0.f);
}

TEST(Wave20Launcher_MissingCaptureAndFailedPreflightPreferTheSceneDiagnostics)
{
    for (const bool map : {false, true})
    {
        const auto invalid = Art::Choose(true, true, true, map);
        EXPECT_FALSE(invalid.showCapture || invalid.canSwitch);
        const auto plain = Art::Choose(false, true, false, map);
        EXPECT_FALSE(plain.showCapture || plain.canSwitch);
        const auto photo = Art::Choose(true, false, false, map);
        EXPECT_TRUE(photo.showCapture && !photo.canSwitch);
        const auto both = Art::Choose(true, true, false, map);
        EXPECT_TRUE(both.canSwitch && both.showCapture != map);
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    namespace Ui = Spark::Ui;
    struct CaptureUi
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* local = ImGui::CreateContext();
        CaptureUi()
        {
            ImGui::SetCurrentContext(local);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {1600.f, 1200.f};
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            unsigned char* pixels = nullptr;
            int w = 0, h = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
            Ui::Install(local, Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::HighContrast),
                        1.5f, 1.f, false);
        }
        CaptureUi(const CaptureUi&) = delete;
        CaptureUi& operator=(const CaptureUi&) = delete;
        ~CaptureUi()
        {
            ImGui::DestroyContext(local);
            ImGui::SetCurrentContext(previous);
        }
        void Begin(ImVec2 size)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(size);
            ImGui::Begin("##CaptureGallery", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        }
        void End()
        {
            ImGui::End();
            ImGui::EndFrame();
        }
    };
} // namespace

TEST(Wave20Launcher_HighContrastImageUsesTheBorrowedTextureAndTopLeftUVs)
{
    CaptureUi ui;
    constexpr std::uintptr_t texture = 524287;
    ui.Begin({900.f, 620.f});
    const ImVec2 slot{440.f, 192.f};
    const auto origin = ImGui::GetCursorScreenPos();
    EXPECT_FALSE(Art::Draw(0, slot));
    EXPECT_NEAR(ImGui::GetCursorScreenPos().y, origin.y, .001f);
    ASSERT_TRUE(Art::Draw(texture, slot));
    const auto* list = ImGui::GetWindowDrawList();
    int matched = 0;
    float uMin = 1.f, uMax = 0.f, vMin = 1.f, vMax = 0.f;
    for (const auto& cmd : list->CmdBuffer)
    {
        if (!cmd.ElemCount || cmd.TexRef.GetTexID() != texture)
        {
            continue;
        }
        ++matched;
        for (unsigned i = 0; i < cmd.ElemCount; ++i)
        {
            const auto index = list->IdxBuffer[static_cast<int>(cmd.IdxOffset + i)];
            const auto& vertex = list->VtxBuffer[static_cast<int>(cmd.VtxOffset + index)];
            EXPECT_NEAR(vertex.uv.x, std::clamp((vertex.pos.x - origin.x - 44.f) / 352.f, 0.f, 1.f), .001f);
            EXPECT_NEAR(vertex.uv.y, std::clamp((vertex.pos.y - origin.y) / 192.f, 0.f, 1.f), .001f);
            uMin = std::min(uMin, vertex.uv.x);
            uMax = std::max(uMax, vertex.uv.x);
            vMin = std::min(vMin, vertex.uv.y);
            vMax = std::max(vMax, vertex.uv.y);
        }
    }
    EXPECT_TRUE(matched > 0);
    EXPECT_TRUE(uMin < .01f && vMin < .01f && uMax > .99f && vMax > .99f);
    ui.End();
}

TEST(Wave20Launcher_KeyboardSwitchRoundTripsAcrossUnavailableTemplates)
{
    CaptureUi ui;
    SparkLauncher::LauncherViewState state;
    ImGuiID toggle = 0;
    const auto draw = [&](bool uploaded)
    {
        ui.Begin({690.f, 480.f});
        const auto mode = Art::Choose(uploaded, true, false, state.preferSceneMap);
        toggle = ImGui::GetID(Art::kShowMap);
        EXPECT_EQ(toggle, ImGui::GetID(Art::kShowCapture));
        Art::DrawSwitch(mode, state.preferSceneMap);
        ui.End();
    };
    draw(true);
    draw(true);
    ImGui::ActivateItemByID(toggle);
    draw(true);
    EXPECT_TRUE(state.preferSceneMap);
    draw(false);
    EXPECT_TRUE(state.preferSceneMap);
    draw(true);
    ImGui::ActivateItemByID(toggle);
    draw(true);
    EXPECT_FALSE(state.preferSceneMap);
}

TEST(Wave20Launcher_PhotoRowReflowsWithoutLosingTheLastKeyboardTarget)
{
    constexpr std::array<int, 10> indices{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    static_assert(indices.size() == SparkLauncher::kBuiltinTemplates.size());
    for (const int last : {8, 9})
    {
        CaptureUi ui;
        SparkLauncher::TemplateGridState grid;
        const auto visible = std::span<const int>(indices).first(static_cast<std::size_t>(last + 1));
        bool lastVisible = false;
        const auto draw = [&](float width, float height)
        {
            ui.Begin({width, height});
            lastVisible = false;
            const auto card = [&](int index, ImVec2 size)
            {
                ImGui::InvisibleButton("##Select", size, ImGuiButtonFlags_EnableNav);
                if (index == last)
                {
                    const auto y = ImGui::GetWindowPos().y;
                    lastVisible = ImGui::IsItemVisible() && ImGui::GetItemRectMin().y >= y &&
                                  ImGui::GetItemRectMax().y <= y + ImGui::GetWindowHeight();
                }
            };
            EXPECT_TRUE(SparkLauncher::DrawTemplateCards(grid, visible, last, false, true, card));
            ui.End();
        };
        for (int i = 0; i < 4; ++i)
        {
            draw(1480.f, 1140.f);
        }
        EXPECT_TRUE(grid.columns > 1);
        EXPECT_TRUE(lastVisible);
        const float originalPitch = grid.rowPitch;
        for (int i = 0; i < 4; ++i)
        {
            draw(440.f, 470.f);
        }
        EXPECT_EQ(grid.columns, 1);
        EXPECT_TRUE(grid.rowPitch < originalPitch);
        EXPECT_TRUE(lastVisible);
    }
}
#endif
