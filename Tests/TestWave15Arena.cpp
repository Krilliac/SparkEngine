#include "TestFramework.h"

#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Input/InputManager.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>

namespace
{
    struct IonCourt
    {
        std::filesystem::path previous = std::filesystem::current_path();
        World world;
        InputManager input;
        struct Context final : EngineContext
        {
            bool headless = true;
            bool IsHeadless() const override { return headless; }
        } context;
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
            context.SetGraphics(nullptr);
            context.SetAudio(nullptr);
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
    EXPECT_NEAR(cyan->rotation.y, 0.0f, 0.001f);
}

TEST(Wave15Arena_PanelStopsBothAttacksButAnOpenLaneAndFreshPressScore)
{
    // Exercise the optional presentation with real ECS components and no GPU submissions.
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    GraphicsEngine graphics;
    IonCourt arena;
    arena.context.SetGraphics(&graphics);
    // Providing a graphics stub must leave a headless match at the authored entity count.
    ASSERT_TRUE(arena.Begin());
    EXPECT_EQ(arena.world.GetEntityCount(), 26u);
    EXPECT_TRUE(arena.Find<Transform>("Ion spark 0") == nullptr);
    arena.module.OnUnload();
    EXPECT_EQ(arena.world.GetEntityCount(), 0u);

    arena.context.headless = false;
    arena.context.SetAudio(&audio);
    ASSERT_TRUE(arena.module.OnLoad(&arena.context));
    arena.module.OnResize(720, 1280);
    auto* spark = arena.Find<Transform>("Ion spark 0");
    auto* tracer = arena.Find<MeshRenderer>("Ion spark 0");
    auto* node = arena.Find<Transform>("Northwest Energy Node");
    ASSERT_TRUE(spark && tracer && node);
    const float initialX = spark->position.x;
    const float initialRadius = node->scale.x;
    for (int i = 0; i < 16; ++i)
    {
        arena.Step(1.0f / 60.0f);
    }
    EXPECT_TRUE(tracer->visible);
    EXPECT_GT(spark->position.x, initialX + 1.0f);
    EXPECT_LT(node->scale.x, initialRadius);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    const Spark::TemplateTransform lens{0, 23, -13, 60, 0, 0, 1, 1, 1};
    const auto frame = IonCourtMotion::BroadcastCamera(lens, arena.module.GetPhaseSecondsRemaining(), 9.f / 16.f);
    EXPECT_GT(frame.rotY, 10.f);
    EXPECT_GT(frame.posY, lens.posY);
    // Project all four corners through the actual 58-degree lens at the portrait capture size.
    constexpr float rad = std::numbers::pi_v<float> / 180.f;
    const float yaw = frame.rotY * rad;
    const float pitch = frame.rotX * rad;
    for (const float x : {-10.f, 10.f})
    {
        for (const float z : {-10.f, 10.f})
        {
            const float dx = x - frame.posX;
            const float dz = z - frame.posZ;
            const float right = dx * std::cos(yaw) - dz * std::sin(yaw);
            const float forward = dx * std::sin(yaw) + dz * std::cos(yaw);
            const float up = forward * std::sin(pitch) - frame.posY * std::cos(pitch);
            const float depth = forward * std::cos(pitch) + frame.posY * std::sin(pitch);
            EXPECT_LT(std::abs(right), depth * std::tan(29.f * rad) * (9.f / 16.f));
            EXPECT_LT(std::abs(up), depth * std::tan(29.f * rad));
        }
    }
    EXPECT_EQ(IonCourtMotion::BroadcastCamera(lens, 1.f, 16.f / 9.f).rotY, lens.rotY);

    arena.Step(5.0f);
    ASSERT_TRUE(arena.module.GetMatchState().phase == MatchPhase::InProgress);
    EXPECT_FALSE(tracer->visible);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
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

    // Restore both authored spawns, then walk into range with both attacks still held.
    // Editing the transforms directly at melee range would also move the respawn points.
    cyan->position = {-6.f, 0.f, 0.f};
    magenta->position = {6.f, 0.f, 0.f};
    arena.Key('D', true);
    arena.Key('J', true);
    for (int frame = 0; frame < 3; ++frame)
    {
        arena.Step(.25f);
    }
    arena.Key('D', false);
    arena.Key('J', false);
    EXPECT_NEAR(cyan->position.x, -1.5f, .001f);
    EXPECT_NEAR(magenta->position.x, 1.5f, .001f);
    EXPECT_TRUE(arena.module.GetPlayers()[0].isAlive && arena.module.GetPlayers()[1].isAlive);
    EXPECT_FALSE(tracer->visible);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    arena.Key('O', false);
    arena.Step();
    arena.Key('O', true);
    arena.Step();
    EXPECT_EQ(arena.module.GetMatchState().teamMagentaScore, 1u);
    EXPECT_FALSE(arena.module.GetPlayers()[0].isAlive);
    EXPECT_TRUE(tracer->visible);
    EXPECT_NEAR(spark->position.x, cyan->position.x + 0.32f, 0.001f);
    EXPECT_FALSE(arena.module.RecordElimination(2, 1));
    arena.Step();
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{2});
#endif
    arena.Step(3.0f);
    EXPECT_FALSE(tracer->visible);
    EXPECT_TRUE(arena.module.GetPlayers()[0].isAlive);
    EXPECT_NEAR(cyan->position.x, -6.0f, 0.0001f);
    EXPECT_NEAR(cyan->position.z, 0.0f, 0.0001f);
    EXPECT_NEAR(cyan->scale.x, 2.25f, 0.0001f);
    EXPECT_EQ(arena.module.GetMatchState().teamMagentaScore, 1u);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{2});
#endif
    arena.module.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    EXPECT_TRUE(arena.Find<Transform>("Ion spark 0") == nullptr);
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
