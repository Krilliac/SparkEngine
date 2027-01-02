/**
 * @file TestShowcaseMeridian.cpp
 * @brief Sun Court production scene, linked dials, saves, camera and HUD.
 */
#include "TestFramework.h"
#include "../GameModules/SparkGame/Source/Core/GameplayShowcase.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include <Spark/EventSystem.h>
#include <Spark/NativeDiagnostics.h>

#ifdef SPARK_TEST_HAS_IMGUI
#include <imgui_internal.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using CourtDiagnostics = Spark::NativeDiagnostics;

    struct MeridianCourt
    {
        struct Context final : EngineContext
        {
            bool headless = false;
            bool IsHeadless() const override { return headless; }
        } context;
        World world;
        Spark::EventBus bus;
        GameplayShowcase gallery;

        MeridianCourt()
        {
            context.SetWorld(&world);
            context.SetEventBus(&bus);
        }
        ~MeridianCourt() { gallery.Shutdown(); }

        uint32_t Find(std::string_view name)
        {
            for (const auto id : CourtDiagnostics::WorldFindEntitiesByNamePrefix(world, name))
            {
                if (CourtDiagnostics::WorldGetEntityName(world, id) == name)
                {
                    return id;
                }
            }
            return UINT32_MAX;
        }

        bool At(unsigned chart, ShowcaseMeridian::Dials expected)
        {
            auto state = gallery.ReadCalibration();
            return state && state->chart == chart && state->dials == expected;
        }

        float Glow(std::string_view name)
        {
            const auto id = Find(name);
            if (!CourtDiagnostics::WorldHasMesh(world, id))
            {
                return -1.0f;
            }
            return world.GetComponent<MeshRenderer>(static_cast<EntityID>(id))->emissive;
        }
    };

    struct MeridianSave
    {
        Spark::SaveSystem& saves = Spark::SaveSystem::GetInstance();
        std::string previous = saves.GetSaveDirectory();
        fs::path root =
            fs::temp_directory_path() /
            ("spark-meridian-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        bool created = fs::create_directory(root);
        ~MeridianSave()
        {
            saves.SetSaveDirectory(previous);
            std::error_code ignored;
            if (created)
            {
                fs::remove_all(root, ignored);
            }
        }
    };
} // namespace

TEST(ShowcaseMeridian_CourtUsesTheImportedKeepersAndMatchingPlinths)
{
    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    EXPECT_TRUE(f.At(0, {}));
    EXPECT_EQ(f.gallery.GetOutcome().exhibitPlaced, 4u);
    EXPECT_EQ(f.gallery.GetOutcome().spawnedCount, 3u);
    f.gallery.SpawnEntity("CoroutineTarget");

    const fs::path root(SPARK_TEST_SOURCE_DIR);
    std::set<std::string> seen;
    for (const auto id : CourtDiagnostics::WorldGetMeshEntities(f.world))
    {
        const auto path = CourtDiagnostics::WorldGetMeshPath(f.world, id);
        if (!path.starts_with("Assets/Models/Showcase/Meridian/") || !seen.insert(path).second)
        {
            continue;
        }
        Spark::Graphics::Detail::OBJStaticMeshData mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(root / path, mesh, error));
        ASSERT_FALSE(mesh.vertices.empty());
        ASSERT_FALSE(mesh.submeshes.empty());
        for (const auto& submesh : mesh.submeshes)
        {
            EXPECT_GE(submesh.materialId, 0);
        }
        const auto name = CourtDiagnostics::WorldGetEntityName(f.world, id);
        const bool keeper = name == "Player" || name == "Enemy_Alpha" || name == "Enemy_Bravo";
        if (keeper || name == "CoroutineTarget")
        {
            const auto foot =
                std::min_element(mesh.vertices.begin(), mesh.vertices.end(),
                                 [](const auto& a, const auto& b) { return a.position[1] < b.position[1]; });
            EXPECT_NEAR(foot->position[1], keeper ? 0.079f : 0.0f, 0.001f);
            EXPECT_GE(mesh.submeshes.size(), size_t{6});
            const auto expected = name == "Player"        ? "lunar.obj"
                                  : name == "Enemy_Alpha" ? "solar.obj"
                                  : name == "Enemy_Bravo" ? "stellar.obj"
                                                          : "helper.obj";
            EXPECT_TRUE(path.ends_with(expected));
        }
        if (name == "Showcase_Chart" || name == "Showcase_MeridianSky")
        {
            const auto* renderer = f.world.GetComponent<MeshRenderer>(static_cast<EntityID>(id));
            ASSERT_TRUE(renderer != nullptr);
            const std::string stem = name == "Showcase_Chart" ? "map" : "celestial";
            EXPECT_EQ(renderer->materialPath, "Assets/Materials/Showcase/Meridian/" + stem + ".json");
            EXPECT_TRUE(fs::is_regular_file(root / renderer->materialPath));
            EXPECT_TRUE(fs::is_regular_file(root / "Assets/Textures/Showcase/Meridian" / (stem + ".png")));
            EXPECT_FALSE(renderer->castShadows);
        }
    }
    EXPECT_EQ(seen.size(), size_t{11});
}

TEST(ShowcaseMeridian_TurnsSelectRealActorsAndPublishOnlyOnAcceptedMoves)
{
    MeridianCourt f;
    std::vector<std::string> signals;
    auto subscription = f.bus.Subscribe<Spark::InputActionEvent>(
        [&](const auto& action) { signals.push_back(action.actionName + (action.pressed ? "+" : "-")); });
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    const auto before = GameplayShowcase::FormatOutcome(f.gallery.GetOutcome());
    EXPECT_FALSE(f.gallery.TurnDial(0));
    EXPECT_FALSE(f.gallery.ResetCalibration());
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    EXPECT_FALSE(f.gallery.AdvanceCalibration());
    EXPECT_FALSE(f.gallery.TurnDial(3));
    EXPECT_TRUE(signals.empty());
    ASSERT_TRUE(f.At(1, {5, 4, 5}));
    ASSERT_TRUE(f.gallery.TurnDial(2));
    EXPECT_TRUE(f.At(1, {0, 4, 0}));
    EXPECT_TRUE(f.gallery.GetSelectedEntity() == f.Find("Enemy_Bravo"));
    EXPECT_GT(f.Glow("Showcase_LunarNeedle"), f.Glow("Showcase_SolarNeedle"));
    ASSERT_TRUE(f.gallery.ResetCalibration());
    EXPECT_TRUE(f.At(1, {5, 4, 5}));
    ASSERT_TRUE(f.gallery.TurnDial(0));
    ASSERT_TRUE(f.gallery.TurnDial(1));
    EXPECT_TRUE(f.At(1, {}));
    EXPECT_TRUE(f.gallery.GetSelectedEntity() == f.Find("Enemy_Alpha"));
    EXPECT_GT(f.Glow("Showcase_SolarTrophy"), 0.5f);
    EXPECT_FALSE(f.gallery.TurnDial(1));
    EXPECT_FALSE(f.gallery.ResetCalibration());
    const std::vector<std::string> expected{"Meridian.Star+", "Meridian.Star-", "Meridian.Moon+",
                                            "Meridian.Moon-", "Meridian.Sun+",  "Meridian.Sun-"};
    EXPECT_TRUE(signals == expected);
    EXPECT_EQ(GameplayShowcase::FormatOutcome(f.gallery.GetOutcome()), before);
}

TEST(ShowcaseMeridian_HintsCompleteEveryChartAndReplayWithoutRespawning)
{
    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    const auto count = f.world.GetEntityCount();
    const unsigned lengths[] = {2, 5, 7};
    for (unsigned chart = 1; chart <= 3; ++chart)
    {
        ASSERT_TRUE(f.gallery.AdvanceCalibration());
        EXPECT_EQ(f.Glow("Showcase_SolarTrophy"), 0.0f);
        for (unsigned n = 0; n < lengths[chart - 1]; ++n)
        {
            const auto state = f.gallery.ReadCalibration();
            ASSERT_TRUE(state.has_value());
            EXPECT_EQ(state->chart, chart);
            const auto hint = state->Hint();
            ASSERT_TRUE(hint.has_value());
            ASSERT_TRUE(f.gallery.TurnDial(*hint));
        }
        ASSERT_TRUE(f.At(chart, {}));
        EXPECT_FALSE(f.gallery.ReadCalibration()->Hint().has_value());
    }
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    EXPECT_TRUE(f.At(1, {5, 4, 5}));
    EXPECT_EQ(f.world.GetEntityCount(), count);
}

TEST(ShowcaseMeridian_QuicksaveRestoresProgressBindingsAndVictory)
{
    MeridianSave save;
    ASSERT_TRUE(save.created);
    ASSERT_TRUE(save.saves.Initialize(save.root.generic_string()));
    MeridianCourt f;
    f.context.SetSaveSystem(&save.saves);
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    ASSERT_TRUE(f.gallery.TurnDial(0));
    EXPECT_TRUE(f.At(1, {0, 5, 5}));
    EXPECT_EQ(f.gallery.DoQuickSave(), std::string("QuickSave successful"));
    ASSERT_TRUE(save.saves.SaveExists("__quicksave"));
    ASSERT_TRUE(f.gallery.TurnDial(1));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    f.gallery.SpawnEntity("Player");
    EXPECT_STR_CONTAINS(f.gallery.DoQuickLoad(), "QuickLoad successful");
    ASSERT_TRUE(f.At(1, {0, 5, 5}));
    EXPECT_EQ(f.gallery.GetOutcome().spawnedCount, 3u);
    ASSERT_TRUE(f.gallery.TurnDial(1));
    ASSERT_TRUE(f.At(1, {}));
    EXPECT_TRUE(f.gallery.GetSelectedEntity() == f.Find("Enemy_Alpha"));
    EXPECT_EQ(f.gallery.DoQuickSave(), std::string("QuickSave successful"));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    EXPECT_STR_CONTAINS(f.gallery.DoQuickLoad(), "QuickLoad successful");
    ASSERT_TRUE(f.At(1, {}));
    EXPECT_GT(f.Glow("Showcase_SolarTrophy"), 0.5f);
    EXPECT_FALSE(f.gallery.TurnDial(0));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    EXPECT_TRUE(f.At(2, {2, 3, 3}));
    f.gallery.Shutdown();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(ShowcaseMeridian_OverlappingOwnersDoNotMixOrReplaceLiveSnapshots)
{
    MeridianSave save;
    ASSERT_TRUE(save.created);
    ASSERT_TRUE(save.saves.Initialize(save.root.generic_string()));
    MeridianCourt f;
    f.context.SetSaveSystem(&save.saves);
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    ASSERT_TRUE(f.At(1, {5, 4, 5}));
    EXPECT_EQ(f.gallery.DoQuickSave(), std::string("QuickSave successful"));
    GameplayShowcase replacement;
    ASSERT_TRUE(replacement.Initialize(&f.context));
    const auto count = f.world.GetEntityCount();
    EXPECT_STR_CONTAINS(f.gallery.DoQuickSave(), "handoff");
    EXPECT_STR_CONTAINS(replacement.DoQuickLoad(), "handoff");
    EXPECT_EQ(f.world.GetEntityCount(), count);
    EXPECT_TRUE(f.At(1, {5, 4, 5}));
    replacement.Shutdown();
    EXPECT_STR_CONTAINS(f.gallery.DoQuickLoad(), "QuickLoad successful");
    EXPECT_TRUE(f.At(1, {5, 4, 5}));
}

TEST(ShowcaseMeridian_DeadDetachedAndTransferredKeepersCannotMoveTheDials)
{
    World replacement;
    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    const auto keeper = f.Find("Player");
    ASSERT_TRUE(keeper != UINT32_MAX);
    CourtDiagnostics::WorldSetActive(f.world, keeper, false);
    EXPECT_FALSE(f.gallery.TurnDial(2));
    CourtDiagnostics::WorldSetActive(f.world, keeper, true);
    f.gallery.DamageEntity(keeper, 100);
    EXPECT_FALSE(f.gallery.ReadCalibration().has_value());
    EXPECT_FALSE(f.gallery.TurnDial(0));
    f.gallery.HealEntity(keeper, 25);
    ASSERT_TRUE(f.At(1, {5, 4, 5}));

    const auto other = CourtDiagnostics::WorldCreateEntity(replacement, "Sentinel");
    CourtDiagnostics::WorldSetHealth(replacement, other, 78, 100);
    f.context.SetWorld(&replacement);
    EXPECT_FALSE(f.gallery.TurnDial(0));
    EXPECT_FALSE(f.gallery.ResetCalibration());
    f.context.SetWorld(&f.world);
    ASSERT_TRUE(f.At(1, {5, 4, 5}));
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});

    const auto hand = f.Find("Showcase_LunarNeedle");
    ASSERT_TRUE(hand != UINT32_MAX);
    CourtDiagnostics::WorldAttachOwnerProbe(f.world, hand, 1537, {});
    EXPECT_FALSE(f.gallery.TurnDial(1));
    EXPECT_FALSE(f.gallery.ReadCalibration().has_value());
    f.gallery.Shutdown();
    ASSERT_TRUE(CourtDiagnostics::WorldIsOwnedByNonce(f.world, hand, 1537));
    float p[3], r[3], s[3];
    ASSERT_TRUE(CourtDiagnostics::WorldGetTransform(f.world, hand, p, r, s));
    EXPECT_EQ(r[1], 300.0f);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
}

TEST(ShowcaseMeridian_RejectsCorruptOrMissingHandsBeforeRewards)
{
    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    ASSERT_TRUE(f.gallery.TurnDial(0));
    const auto hand = f.Find("Showcase_StellarNeedle");
    ASSERT_TRUE(hand != UINT32_MAX);
    float p[3], r[3], s[3];
    ASSERT_TRUE(CourtDiagnostics::WorldGetTransform(f.world, hand, p, r, s));
    for (float angle : {59.5f, 240.0f, 360.0f})
    {
        r[1] = angle;
        CourtDiagnostics::WorldSetTransform(f.world, hand, p, r, s);
        EXPECT_FALSE(f.gallery.TurnDial(1));
        EXPECT_EQ(f.Glow("Showcase_SolarTrophy"), 0.0f);
    }
    r[1] = 300.0f;
    CourtDiagnostics::WorldSetTransform(f.world, hand, p, r, s);
    ASSERT_TRUE(f.At(1, {0, 5, 5}));
    CourtDiagnostics::WorldRemoveMesh(f.world, hand);
    EXPECT_FALSE(f.gallery.TurnDial(1));
    EXPECT_FALSE(f.gallery.AdvanceCalibration());
    EXPECT_EQ(f.Glow("Showcase_SolarTrophy"), 0.0f);
}

TEST(ShowcaseMeridian_OrbitReturnsToGalleryAndYieldsToHost)
{
    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    auto camera = f.Find("Showcase_MainCamera");
    ASSERT_TRUE(camera != UINT32_MAX);
    float p[3], r[3], s[3];
    f.gallery.SetCameraOrbitEnabled(true);
    f.gallery.Update(0.15f);
    ASSERT_TRUE(CourtDiagnostics::WorldGetTransform(f.world, camera, p, r, s));
    EXPECT_NEAR(p[1], 3.59f, 0.001f);
    EXPECT_NEAR(std::hypot(p[0], p[2]), 3.394f, 0.001f);
    f.gallery.SetCameraOrbitEnabled(false);
    ASSERT_TRUE(CourtDiagnostics::WorldGetTransform(f.world, camera, p, r, s));
    EXPECT_NEAR(p[1], 9.5f, 0.001f);
    EXPECT_NEAR(r[0], 23.8f, 0.001f);
    EXPECT_NEAR(r[1], 11.8f, 0.001f);
    const auto sky = f.Find("Showcase_MeridianSky");
    ASSERT_TRUE(CourtDiagnostics::WorldIsMeshVisible(f.world, sky));
    auto* view = f.world.GetComponent<Camera>(static_cast<EntityID>(camera));
    ASSERT_TRUE(view != nullptr);
    view->isMainCamera = false;
    f.gallery.Update(0.016f);
    camera = f.Find("Showcase_MainCamera");
    ASSERT_TRUE(camera != UINT32_MAX);
    const auto* restored = f.world.GetComponent<Camera>(static_cast<EntityID>(camera));
    ASSERT_TRUE(restored != nullptr);
    EXPECT_TRUE(restored->isMainCamera);
    const auto host = f.world.CreateEntity("ObservingHost");
    f.world.AddComponent<Transform>(host, Transform{{11, 22, 33}, {}, {1, 1, 1}});
    f.world.AddComponent<Camera>(host, Camera{73.0f, 0.1f, 5000.0f, true});
    f.gallery.SetCameraOrbitEnabled(true);
    f.gallery.Update(0.016f);
    EXPECT_FALSE(f.gallery.GetOutcome().stageCameraOwned);
    EXPECT_FALSE(CourtDiagnostics::WorldIsMeshVisible(f.world, sky));
    EXPECT_EQ(CourtDiagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
    EXPECT_EQ(f.world.GetComponent<Transform>(host)->position.x, 11.0f);
    f.world.DestroyEntity(host);
    f.gallery.Update(0.016f);
    EXPECT_TRUE(f.gallery.GetOutcome().stageCameraOwned);
    EXPECT_TRUE(CourtDiagnostics::WorldIsMeshVisible(f.world, sky));
    EXPECT_EQ(CourtDiagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
}

TEST(ShowcaseMeridian_HeadlessRemainsAnActorOnlyShowcase)
{
    MeridianCourt f;
    f.context.headless = true;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    EXPECT_FALSE(f.gallery.AdvanceCalibration());
    EXPECT_FALSE(f.gallery.TurnDial(1));
    EXPECT_FALSE(f.gallery.ResetCalibration());
    EXPECT_FALSE(f.gallery.ReadCalibration().has_value());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{3});
    EXPECT_EQ(f.gallery.GetOutcome().stageTracked, 0u);
    EXPECT_EQ(CourtDiagnostics::WorldGetMeshPath(f.world, f.Find("Player")),
              std::string("Assets/Models/character.obj"));
    f.gallery.Shutdown();
    f.context.headless = false;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    ASSERT_TRUE(f.gallery.AdvanceCalibration());
    f.gallery.Shutdown();
    EXPECT_FALSE(f.gallery.ReadCalibration().has_value());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(ShowcaseMeridian_HeadlessExhibitRequiresAnExplicitRequestAndOwnsOnlyTheKit)
{
    MeridianCourt f;
    f.context.headless = true;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    EXPECT_EQ(f.gallery.GetOutcome().exhibitPlaced, 0u);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{3});
    ASSERT_TRUE(f.gallery.SpawnExhibit());
    ASSERT_TRUE(f.gallery.SpawnExhibit());
    const auto outcome = f.gallery.GetOutcome();
    EXPECT_EQ(outcome.exhibitPlaced, 4u);
    EXPECT_EQ(outcome.spawnedCount, 3u);
    EXPECT_EQ(outcome.stageTracked, 0u);
    EXPECT_FALSE(outcome.stageCameraOwned);
    EXPECT_TRUE(CourtDiagnostics::WorldGetCameraEntities(f.world).empty());
    EXPECT_FALSE(f.gallery.ReadCalibration().has_value());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{7});

    const auto exhibits = CourtDiagnostics::WorldFindEntitiesByTag(f.world, "showcase.exhibit");
    ASSERT_EQ(exhibits.size(), size_t{4});
    std::set<std::string> paths;
    for (const auto id : exhibits)
    {
        EXPECT_TRUE(CourtDiagnostics::WorldIsOwnedByNonce(f.world, id, reinterpret_cast<uintptr_t>(&f.gallery)));
        const auto path = CourtDiagnostics::WorldGetMeshPath(f.world, id);
        EXPECT_TRUE(path.starts_with("Assets/Models/Showcase/Kit/"));
        EXPECT_TRUE(fs::is_regular_file(fs::path(SPARK_TEST_SOURCE_DIR) / path));
        paths.insert(path);
    }
    EXPECT_EQ(paths.size(), size_t{4});

    CourtDiagnostics::WorldDestroyEntity(f.world, exhibits.front());
    const auto foreign = f.world.CreateEntity("Foreign");
    EXPECT_FALSE(f.gallery.SpawnExhibit());
    f.gallery.Shutdown();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(CourtDiagnostics::WorldIsEntityValid(f.world, static_cast<uint32_t>(foreign)));
    EXPECT_FALSE(f.gallery.SpawnExhibit());
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(ShowcaseMeridian_ProductionHudButtonsDriveTheLinkedDials)
{
    struct HudContext
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* owned = ImGui::CreateContext();
        ~HudContext()
        {
            ImGui::DestroyContext(owned);
            ImGui::SetCurrentContext(previous);
        }
    } hud;
    ImGui::SetCurrentContext(hud.owned);
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1024, 640);
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    MeridianCourt f;
    ASSERT_TRUE(f.gallery.Initialize(&f.context));
    const auto frame = [&]
    {
        ImGui::NewFrame();
        f.gallery.RenderDebugUI();
        ImGui::EndFrame();
    };
    frame();
    frame();
    auto* window = ImGui::FindWindowByName("Spark Engine Showcase HUD");
    ASSERT_TRUE(window && window->Active);
    EXPECT_LT(window->Size.x, io.DisplaySize.x * 0.4f);
    const auto press = [&](const char* label)
    {
        ImGui::ActivateItemByID(window->GetID(label));
        frame();
        frame();
    };
    press("###MeridianAdvance");
    ASSERT_TRUE(f.At(1, {5, 4, 5}));
    press("###MeridianKeeper0");
    ASSERT_TRUE(f.At(1, {0, 5, 5}));
    press("###MeridianKeeper1");
    ASSERT_TRUE(f.At(1, {}));
    press("###MeridianAdvance");
    ASSERT_TRUE(f.At(2, {2, 3, 3}));
    EXPECT_LT(window->Size.y, io.DisplaySize.y);
    io.DisplaySize = ImVec2(640, 720);
    ImGui::GetStyle().FontScaleMain = 2.0f;
    frame();
    frame();
    press("###MeridianKeeper2");
    EXPECT_TRUE(f.At(2, {3, 3, 4}));
    EXPECT_LT(window->Size.x, io.DisplaySize.x * 0.4f);
    EXPECT_LT(window->Size.y, io.DisplaySize.y);
}
#endif
