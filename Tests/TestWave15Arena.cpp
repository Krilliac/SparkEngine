#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Input/InputManager.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

namespace
{
    struct IonCourt
    {
        std::filesystem::path previous = std::filesystem::current_path();
        World world;
        InputManager input;
        EngineContext context;
        MultiplayerArenaModule module;

        IonCourt()
        {
            context.SetWorld(&world);
            context.SetInput(&input);
            std::filesystem::current_path(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Templates" /
                                          "MultiplayerArena");
        }

        ~IonCourt()
        {
            module.OnUnload();
            context.SetWorld(nullptr);
            context.SetInput(nullptr);
            std::error_code error;
            std::filesystem::current_path(previous, error);
        }

        template <typename T> T* Find(const char* name)
        {
            for (EntityID id : world.GetEntitiesWith<NameComponent>())
            {
                const auto* entity = world.GetComponent<NameComponent>(id);
                if (entity && entity->name == name)
                {
                    return world.GetComponent<T>(id);
                }
            }
            return nullptr;
        }

        bool Begin()
        {
            if (!module.OnLoad(&context))
            {
                return false;
            }
            module.OnUpdate(0.1f);
            module.OnUpdate(5.0f);
            return module.GetMatchState().phase == MatchPhase::InProgress;
        }

        void Key(int key, bool down) { input.HandleMessage(down ? WM_KEYDOWN : WM_KEYUP, static_cast<WPARAM>(key), 0); }

        void Step(float seconds = 0.1f)
        {
            input.Update();
            module.OnUpdate(seconds);
        }
    };
} // namespace

TEST(Wave15Arena_LiveSceneDrawablesHaveLocalPalettesAndMatchingCoverFootprints)
{
    using namespace Spark::Graphics::Detail;
    IonCourt arena;
    const auto sentinel = arena.world.CreateEntity("Unrelated host entity");
    ASSERT_TRUE(arena.Begin());
    ASSERT_EQ(arena.world.GetEntityCount(), 27u);
    for (const auto* name :
         {"Cyan Player", "Magenta Player", "Shield Pickup", "Ground", "North Wall", "East Wall",
          "Northwest Corner Pylon", "Cyan Midfield Cover", "Magenta Midfield Cover", "Northwest Energy Node"})
    {
        const auto* renderer = arena.Find<MeshRenderer>(name);
        ASSERT_TRUE(renderer != nullptr);
        ASSERT_TRUE(renderer->meshPath.starts_with("Assets/Models/IonCourt/"));
        EXPECT_TRUE(renderer->visible);
        OBJStaticMeshData geometry;
        std::string error;
        ASSERT_TRUE(LoadOBJStaticMesh(renderer->meshPath, geometry, error));
        ASSERT_TRUE(geometry.submeshes.size() >= 2);
        EXPECT_TRUE(std::all_of(geometry.submeshes.begin(), geometry.submeshes.end(),
                                [](const auto& range) { return range.materialId >= 0 && range.indexCount > 0; }));
        if (std::string_view(name).contains("Cover") || std::string_view(name).contains("Pylon"))
        {
            ASSERT_TRUE(!geometry.vertices.empty());
            for (std::size_t axis : {0u, 2u})
            {
                const auto [lo, hi] = std::minmax_element(geometry.vertices.begin(), geometry.vertices.end(),
                                                          [axis](const auto& a, const auto& b)
                                                          { return a.position[axis] < b.position[axis]; });
                EXPECT_NEAR(lo->position[axis], -0.5f, 0.0001f);
                EXPECT_NEAR(hi->position[axis], 0.5f, 0.0001f);
            }
        }
    }
    arena.module.OnUnload();
    EXPECT_EQ(arena.world.GetEntityCount(), 1u);
    EXPECT_TRUE(arena.world.GetRegistry().valid(sentinel));
}

TEST(Wave15Arena_RotatedCoverSlidesAndTracksSceneEditsAtTheFrameCap)
{
    IonCourt arena;
    ASSERT_TRUE(arena.Begin());
    auto* cyan = arena.Find<Transform>("Cyan Player");
    auto* cover = arena.Find<Transform>("Cyan Midfield Cover");
    ASSERT_TRUE(cyan && cover);
    EXPECT_NEAR(cover->rotation.y, 25.0f, 0.001f);
    cyan->position = {-4.0f, 0.0f, 2.0f};
    arena.Key('W', true);
    arena.Step(0.5f);
    // A free 250 ms stride would finish at the center of this angled panel.
    // The player instead slides along its near face and keeps the 0.65 m foot ring clear.
    EXPECT_NEAR(cyan->position.x, -4.4332f, 0.002f);
    EXPECT_NEAR(cyan->position.z, 2.5710f, 0.002f);

    cover->position = {0.0f, 0.0f, 0.0f};
    cover->rotation.y = 90.0f;
    cover->scale.z = 0.2f;
    cyan->position = {-0.8f, 0.0f, 0.0f};
    arena.Key('W', false);
    arena.Key('D', true);
    arena.Step(0.25f);
    EXPECT_NEAR(cyan->position.x, -0.75f, 0.001f);
    arena.Key('W', true);
    arena.Step(0.25f);
    EXPECT_NEAR(cyan->position.x, -0.75f, 0.001f);
    EXPECT_GT(cyan->position.z, 1.0f);

    // The same movement must be unobstructed when the panel leaves its old location.
    arena.Key('D', false);
    cyan->position = {-4.0f, 0.0f, 2.0f};
    arena.Step(0.25f);
    EXPECT_NEAR(cyan->position.x, -4.0f, 0.001f);
    EXPECT_NEAR(cyan->position.z, 3.5f, 0.001f);
}

TEST(Wave15Arena_PanelStopsBothAttacksButAnOpenLaneAndFreshPressScore)
{
    IonCourt arena;
    ASSERT_TRUE(arena.Begin());
    auto* cyan = arena.Find<Transform>("Cyan Player");
    auto* magenta = arena.Find<Transform>("Magenta Player");
    ASSERT_TRUE(cyan && magenta);
    // Opposite faces of the 25 degree panel, just 2.4 m apart.
    cyan->position = {-4.5071f, 0.0f, 2.4124f};
    magenta->position = {-3.4929f, 0.0f, 4.5876f};
    arena.Key('F', true);
    arena.Key('O', true);
    arena.Step();
    EXPECT_EQ(arena.module.GetMatchState().teamCyanScore, 0u);
    EXPECT_EQ(arena.module.GetMatchState().teamMagentaScore, 0u);

    // Enter the lane with both attacks still held. A blocked hit is never queued.
    cyan->position = {-1.5f, 0.0f, 0.0f};
    magenta->position = {1.5f, 0.0f, 0.0f};
    arena.Step();
    EXPECT_TRUE(arena.module.GetPlayers()[0].isAlive && arena.module.GetPlayers()[1].isAlive);
    arena.Key('O', false);
    arena.Step();
    arena.Key('O', true);
    arena.Step();
    EXPECT_EQ(arena.module.GetMatchState().teamMagentaScore, 1u);
    EXPECT_FALSE(arena.module.GetPlayers()[0].isAlive);
    arena.Step(3.0f);
    EXPECT_TRUE(arena.module.GetPlayers()[0].isAlive);
    EXPECT_NEAR(cyan->position.x, -6.0f, 0.0001f);
    EXPECT_NEAR(cyan->position.z, 0.0f, 0.0001f);
    EXPECT_NEAR(cyan->scale.x, 2.25f, 0.0001f);
    EXPECT_EQ(arena.module.GetMatchState().teamMagentaScore, 1u);
}

TEST(Wave15Arena_OpenSpawnLaneSurvivesTourAndRestart)
{
    IonCourt arena;
    ASSERT_TRUE(arena.Begin());
    for (std::size_t i = 0; i < 3; ++i)
    {
        arena.Key(VK_F2, true);
        arena.Step();
        arena.Step();
        EXPECT_TRUE(arena.module.GetShowcaseView() == &MultiplayerArenaModule::GetShowcase().zones[i]);
        EXPECT_EQ(arena.world.GetEntityCount(), 28u);
        EXPECT_EQ(arena.module.GetMatchState().matchTimer, 0.0f);
        arena.Key(VK_F2, false);
        arena.Step();
    }
    arena.Key(VK_F2, true);
    arena.Step();
    arena.Key(VK_F2, false);
    ASSERT_TRUE(arena.module.GetShowcaseView() == nullptr);
    EXPECT_EQ(arena.world.GetEntityCount(), 26u);
    auto* cyan = arena.Find<Transform>("Cyan Player");
    auto* magenta = arena.Find<Transform>("Magenta Player");
    ASSERT_TRUE(cyan && magenta);
    arena.Key('D', true);
    arena.Key('J', true);
    for (int i = 0; i < 3; ++i)
    {
        arena.Step(0.25f);
    }
    EXPECT_NEAR(cyan->position.x, -1.5f, 0.001f);
    EXPECT_NEAR(magenta->position.x, 1.5f, 0.001f);
    arena.Key('D', false);
    arena.Key('J', false);
    arena.Key('F', true);
    arena.Step();
    EXPECT_EQ(arena.module.GetMatchState().teamCyanScore, 1u);
    arena.Key('R', true);
    arena.Step();
    EXPECT_EQ(arena.module.GetMatchState().teamCyanScore, 0u);
    EXPECT_NEAR(cyan->position.x, -6.0f, 0.001f);
    EXPECT_NEAR(magenta->position.x, 6.0f, 0.001f);
}
