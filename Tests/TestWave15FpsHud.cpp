/** @file TestWave15FpsHud.cpp @brief Camera-space range HUD through the production scene service. */
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#ifdef SPARK_TEST_HAS_IMGUI
#include "ModuleImGuiTestFrame.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace
{
    namespace fs = std::filesystem;
    const fs::path starter = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "FPSStarter";

    struct Projected
    {
        float x, y, width, height;
        float Left() const { return x - width * 0.5f; }
        float Right() const { return x + width * 0.5f; }
        float Top() const { return y - height * 0.5f; }
        float Bottom() const { return y + height * 0.5f; }
    };

    struct HudArena
    {
        fs::path original = fs::current_path();
        fs::path scratch = fs::temp_directory_path() /
                           ("spark-hud-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        bool ownsDirectory = false;
        World world;
        GraphicsEngine graphics; // As in the EmptyProject fixture, no device creation or rendering.
        EngineContext context;
        FPSStarterModule game;

        void Start(bool atlas = true)
        {
            ownsDirectory = fs::create_directory(scratch);
            ASSERT_TRUE(ownsDirectory);
            fs::create_directories(scratch / "Scenes");
            fs::copy_file(starter / "Scenes/Arena.sparkscene", scratch / "Scenes/Arena.sparkscene");
            if (atlas)
            {
                const fs::path texture = Breakwater::RangeHud::kAtlas;
                fs::create_directories((scratch / texture).parent_path());
                fs::copy_file(starter / texture, scratch / texture);
            }
            fs::current_path(scratch);
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            ASSERT_TRUE(game.OnLoad(&context));
            game.OnResize(1280, 720);
        }

        ~HudArena()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            context.SetGraphics(nullptr);
            std::error_code ec;
            fs::current_path(original, ec);
            if (ownsDirectory)
            {
                fs::remove_all(scratch, ec);
            }
        }

        template <class T> const T& Get(std::string_view name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    const auto* item = world.GetComponent<T>(id);
                    ASSERT_TRUE(item != nullptr);
                    return *item;
                }
            }
            throw std::runtime_error("Missing HUD fixture entity");
        }

        // Project the real ECS pose at the authored zero-yaw spawn. Include the renderer's UV and
        // pixels-per-unit factors so double scaling, wrong depth or moving UV origins fail this check.
        Projected Screen(const char* name, int width = 1280, int height = 720)
        {
            const auto& eye = Get<Transform>("Main Camera");
            const auto& lens = Get<Camera>("Main Camera");
            const auto& pose = Get<Transform>(name);
            const auto& sprite = Get<SpriteRenderer>(name);
            ASSERT_TRUE(std::abs(eye.rotation.x) < 0.0001f && std::abs(eye.rotation.y) < 0.0001f);
            const float depth = pose.position.z - eye.position.z;
            ASSERT_TRUE(depth > lens.nearPlane && depth < lens.farPlane);
            const float perUnit =
                static_cast<float>(height) / (2.0f * depth * std::tan(lens.fov * std::numbers::pi_v<float> / 360.0f));
            const auto uv = sprite.sourceRect;
            ASSERT_TRUE(uv.z > uv.x && uv.w > uv.y && uv.x >= 0 && uv.y >= 0 && uv.z <= 1 && uv.w <= 1);
            return {static_cast<float>(width) * 0.5f + (pose.position.x - eye.position.x) * perUnit,
                    static_cast<float>(height) * 0.5f - (pose.position.y - eye.position.y) * perUnit,
                    pose.scale.x * perUnit * static_cast<float>(sprite.textureWidth) * (uv.z - uv.x) /
                        sprite.pixelsPerUnit,
                    pose.scale.y * perUnit * static_cast<float>(sprite.textureHeight) * (uv.w - uv.y) /
                        sprite.pixelsPerUnit};
        }
    };
} // namespace

TEST(Wave15FpsHud_CameraProjectionKeepsTheAimLaneAndRifleClear)
{
    HudArena f;
    f.Start();
    std::size_t count = 0;
    for (auto id : f.world.GetEntitiesWith<SpriteRenderer, NameComponent>())
    {
        if (f.world.GetComponent<NameComponent>(id)->name.starts_with("FPS HUD "))
        {
            ++count;
        }
    }
    EXPECT_EQ(count, 7u);
    for (const auto& [w, h] :
         {std::pair{1264, 681}, std::pair{800, 600}, std::pair{2560, 1080}, std::pair{360, 720}, std::pair{320, 800}})
    {
        f.game.OnResize(w, h);
        f.game.OnResize(0, 0);
        const auto target = f.Screen("FPS HUD Target Background", w, h);
        const auto ammo = f.Screen("FPS HUD Ammo Background", w, h);
        const auto gun = f.Screen("FPS HUD Weapon", w, h);
        const auto reticle = f.Screen("FPS HUD Crosshair", w, h);
        const float wf = static_cast<float>(w), hf = static_cast<float>(h);
        const float scale = std::min(wf / 360.0f, hf / 720.0f);
        EXPECT_NEAR(target.Left(), 20 * scale, 0.02f);
        EXPECT_NEAR(target.Top(), 20 * scale, 0.02f);
        EXPECT_NEAR(ammo.Right(), wf - 20 * scale, 0.02f);
        EXPECT_NEAR(ammo.Bottom(), hf - 20 * scale, 0.02f);
        EXPECT_NEAR(ammo.width, 224 * scale, 0.02f);
        EXPECT_NEAR(ammo.height, 48 * scale, 0.02f);
        EXPECT_NEAR(reticle.x, wf * 0.5f, 0.02f);
        EXPECT_NEAR(reticle.y, hf * 0.5f, 0.02f);
        EXPECT_LT(target.Bottom(), hf * 0.15f);
        EXPECT_GT(gun.Top(), reticle.Bottom());
        EXPECT_LT(gun.Bottom(), ammo.Top() - 34 * scale);
        EXPECT_GT(gun.Left(), 0.0f);
        EXPECT_LT(gun.Right(), wf);
        EXPECT_GT(ammo.Left(), 0.0f);
    }
    f.game.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), 0u);
}

TEST(Wave15FpsHud_HitsMissesAndResetUseTheActualSpriteMasks)
{
    HudArena f;
    f.Start();
    const auto& rounds = f.Get<SpriteRenderer>("FPS HUD Ammo Fill");
    const auto& health = f.Get<SpriteRenderer>("FPS HUD Target Fill");
    const auto& target = f.Get<SpriteRenderer>("FPS HUD Target Background");
    EXPECT_TRUE(rounds.texturePath == Breakwater::RangeHud::kAtlas);
    EXPECT_GT(health.sortingLayer, target.sortingLayer);
    EXPECT_GT(rounds.color.z, rounds.color.x);
    EXPECT_GT(health.color.x, health.color.z);
    const float ammoLeft = f.Screen("FPS HUD Ammo Background").Left() + 12;
    const float targetLeft = f.Screen("FPS HUD Target Background").Left() + 12;
    ASSERT_TRUE(f.game.TryFire(false));
    f.game.OnUpdate(0.25f);
    EXPECT_NEAR(f.Screen("FPS HUD Ammo Fill").width, 175.0f, 0.01f);
    EXPECT_NEAR(f.Screen("FPS HUD Target Fill").width, 200.0f, 0.01f);
    for (int i = 1; i <= 4; ++i)
    {
        ASSERT_TRUE(f.game.TryFire(true));
        f.game.OnUpdate(0.25f);
        const auto magazine = f.Screen("FPS HUD Ammo Fill");
        EXPECT_NEAR(magazine.Left(), ammoLeft, 0.01f);
        EXPECT_NEAR(magazine.width, 25.0f * static_cast<float>(7 - i), 0.01f);
        EXPECT_TRUE(health.visible == (i < 4));
        if (i < 4)
        {
            const auto bar = f.Screen("FPS HUD Target Fill");
            EXPECT_NEAR(bar.Left(), targetLeft, 0.01f);
            EXPECT_NEAR(bar.width, 50.0f * static_cast<float>(4 - i), 0.01f);
        }
    }
    EXPECT_TRUE(f.game.HasWonRound());
    EXPECT_TRUE(target.visible);
    EXPECT_NEAR(target.sourceRect.y, 4.0f / 512.0f, 0.0001f);
    f.game.ResetRound();
    EXPECT_TRUE(health.visible);
    EXPECT_NEAR(f.Screen("FPS HUD Target Fill").width, 200.0f, 0.01f);
    EXPECT_NEAR(f.Screen("FPS HUD Ammo Fill").width, 200.0f, 0.01f);
}

TEST(Wave15FpsHud_EmptyReloadAndExhaustionShowDistinctPrompts)
{
    HudArena f;
    f.Start();
    const auto& card = f.Get<SpriteRenderer>("FPS HUD Ammo Background");
    const auto& rounds = f.Get<SpriteRenderer>("FPS HUD Ammo Fill");
    const auto& reload = f.Get<SpriteRenderer>("FPS HUD Reload");
    for (int magazine = 0; magazine < 4; ++magazine)
    {
        for (int shot = 0; shot < 8; ++shot)
        {
            ASSERT_TRUE(f.game.TryFire(false));
            f.game.OnUpdate(0.25f);
        }
        EXPECT_FALSE(rounds.visible);
        EXPECT_FALSE(reload.visible);
        if (magazine == 3)
        {
            EXPECT_FALSE(f.game.BeginReload());
            EXPECT_NEAR(card.sourceRect.y, 340.0f / 512.0f, 0.0001f);
            break;
        }
        EXPECT_NEAR(card.sourceRect.y, 4.0f / 512.0f, 0.0001f);
        ASSERT_TRUE(f.game.BeginReload());
        f.game.OnUpdate(0.25f);
        EXPECT_TRUE(reload.visible);
        EXPECT_FALSE(rounds.visible);
        EXPECT_NEAR(card.sourceRect.y, 284.0f / 512.0f, 0.0001f);
        f.game.OnUpdate(0.75f);
        EXPECT_FALSE(reload.visible);
        EXPECT_TRUE(rounds.visible);
        EXPECT_NEAR(f.Screen("FPS HUD Ammo Fill").width, 200.0f, 0.01f);
    }
}

TEST(Wave15FpsHud_MissingArtRetainsColoredFallbackBars)
{
    HudArena f;
    f.Start(false);
    const auto& ammo = f.Get<SpriteRenderer>("FPS HUD Ammo Fill");
    const auto& target = f.Get<SpriteRenderer>("FPS HUD Target Fill");
    EXPECT_TRUE(ammo.texturePath.empty() && target.texturePath.empty());
    EXPECT_GT(ammo.color.z, ammo.color.x);
    EXPECT_GT(target.color.x, target.color.z);
    ASSERT_TRUE(f.game.TryFire(true));
    f.game.OnUpdate(0.25f);
    EXPECT_NEAR(f.Screen("FPS HUD Ammo Fill").width, 175.0f, 0.01f);
    EXPECT_NEAR(f.Screen("FPS HUD Target Fill").width, 150.0f, 0.01f);
}

TEST(Wave15FpsHud_AtlasContainsIndependentFourAndEightSlotMasks)
{
    uint32_t w{}, h{};
    const auto rgba = Spark::GoldenPng::ReadRGBA(starter / Breakwater::RangeHud::kAtlas, w, h);
    ASSERT_EQ(w, 1024u);
    ASSERT_EQ(h, 1024u);
    ASSERT_EQ(rgba.size(), std::size_t{4} * w * h);
    for (const auto& [count, y] : {std::pair{8u, 928u}, std::pair{4u, 968u}})
    {
        unsigned runs = 0;
        bool painted = false;
        for (unsigned x = 568; x < 968; ++x)
        {
            const auto offset = 4u * (y * w + x);
            const bool opaque = rgba[offset + 3] > 0;
            if (opaque && !painted)
            {
                ++runs;
            }
            if (opaque)
            {
                ASSERT_TRUE(rgba[offset] == 255 && rgba[offset + 1] == 255 && rgba[offset + 2] == 255);
            }
            painted = opaque;
        }
        EXPECT_EQ(runs, count);
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave15FpsHud_HostPaletteReachesNativeSpritesOnTheNextUpdate)
{
    HudArena f;
    f.Start();
    Spark::Ui::Sdk::SparkUiRuntimeBlock theme{};
    theme.size = static_cast<uint16_t>(sizeof(theme));
    theme.scale = 2.0f;
    using Role = Spark::Ui::Sdk::UiRole;
    theme.colors[static_cast<std::size_t>(Role::Info)] = Spark::Ui::Sdk::kFallbackSuccess;
    theme.colors[static_cast<std::size_t>(Role::Error)] = Spark::Ui::Sdk::kFallbackError;
    theme.colors[static_cast<std::size_t>(Role::Warning)] = Spark::Ui::Sdk::kFallbackWarning;
    SparkTest::ModuleImGuiTestFrame frame;
    ImGui::GetIO().UserData = &theme;
    f.game.OnImGui();
    ImGui::GetIO().UserData = nullptr;
    f.game.OnUpdate(0.25f);
    const auto& color = f.Get<SpriteRenderer>("FPS HUD Ammo Fill").color;
    const auto expected = ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::kFallbackSuccess);
    EXPECT_NEAR(color.x, expected.x, 0.001f);
    EXPECT_NEAR(color.y, expected.y, 0.001f);
    EXPECT_NEAR(color.z, expected.z, 0.001f);
}
#endif
