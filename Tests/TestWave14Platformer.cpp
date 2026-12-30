#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Game/TemplateRuntime.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"

#include <cmath>
#include <filesystem>

namespace
{
    constexpr float kWindpostTick = 1.0f / 120.0f;

    void StepWindpost(PlatformerKitModule& module, int ticks)
    {
        for (int i = 0; i < ticks; ++i)
        {
            module.OnUpdate(kWindpostTick);
        }
    }

    struct WindpostLevel
    {
        std::filesystem::path previous = std::filesystem::current_path();
        World world;
        EngineContext context;
        PlatformerKitModule module;

        WindpostLevel()
        {
            context.SetWorld(&world);
            context.SetInput(nullptr);
            std::filesystem::current_path(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "PlatformerKit");
        }

        ~WindpostLevel()
        {
            module.OnUnload();
            std::error_code error;
            std::filesystem::current_path(previous, error);
        }

        EntityID Find(const char* name)
        {
            for (EntityID id : world.GetEntitiesWith<NameComponent>())
            {
                const auto* entity = world.GetComponent<NameComponent>(id);
                if (entity && entity->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }

        // Reach the top of A via movement and contact events, never via setters for the objectives.
        void ClimbFirstPlatform()
        {
            module.SetMoveInput(1.0f);
            StepWindpost(module, 45);
            module.RequestJump();
            StepWindpost(module, 45);
            module.SetMoveInput(0.0f);
            StepWindpost(module, 60);
        }
    };
} // namespace

TEST(Wave14Platformer_StandaloneOriginHasNoPhantomPickupsOrDamage)
{
    PlatformerKitModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    StepWindpost(module, 120);
    EXPECT_EQ(module.GetCoinsRemaining(), 3u);
    EXPECT_FALSE(module.GetState().checkpointActive);
    EXPECT_EQ(module.GetState().deaths, 0u);
    EXPECT_EQ(module.GetState().lives, 3u);
    EXPECT_TRUE(module.GetState().grounded);
    module.OnUnload();
}

TEST(Wave14Platformer_BuffersOnePressOnlyNearLanding)
{
    PlatformerKitModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    ASSERT_TRUE(module.Jump());
    ASSERT_TRUE(module.Jump());
    module.RequestJump();
    StepWindpost(module, 120);
    ASSERT_TRUE(module.GetState().grounded);
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);

    ASSERT_TRUE(module.Jump());
    ASSERT_TRUE(module.Jump());
    StepWindpost(module, 94);
    ASSERT_TRUE(module.GetState().y > 0.0f && module.GetState().velocityY < 0.0f);
    module.RequestJump();
    EXPECT_EQ(module.GetJumpsRemaining(), 0u);
    EXPECT_TRUE(module.GetState().velocityY < 0.0f);
    StepWindpost(module, 9);
    EXPECT_FALSE(module.GetState().grounded);
    EXPECT_TRUE(module.GetState().velocityY > 8.0f);
    EXPECT_EQ(module.GetJumpsRemaining(), 1u);
    StepWindpost(module, 120);
    EXPECT_TRUE(module.GetState().grounded);

    ASSERT_TRUE(module.Jump());
    ASSERT_TRUE(module.Jump());
    module.RequestJump();
    module.HitHazard();
    StepWindpost(module, 1);
    EXPECT_TRUE(module.GetState().grounded);
    EXPECT_EQ(module.GetState().lives, 2u);
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);
    module.OnUnload();
}

TEST(Wave14Platformer_WalkOffSpendsOnlyTheExpiredGroundJump)
{
    WindpostLevel level;
    auto& module = level.module;
    ASSERT_TRUE(module.OnLoad(&level.context));
    for (bool wait : {false, true})
    {
        module.RestartLevel();
        level.ClimbFirstPlatform();
        ASSERT_TRUE(module.GetState().grounded);
        EXPECT_NEAR(module.GetState().y, 2.55f, 0.01f);
        module.SetMoveInput(-1.0f);
        StepWindpost(module, 65);
        module.SetMoveInput(0.0f);
        ASSERT_TRUE(!module.GetState().grounded);
        ASSERT_TRUE(module.GetCoyoteRemaining() > 0.0f);
        EXPECT_EQ(module.GetJumpsRemaining(), 2u);
        if (wait)
        {
            StepWindpost(module, 15);
            ASSERT_TRUE(!module.GetState().grounded);
            EXPECT_EQ(module.GetCoyoteRemaining(), 0.0f);
            EXPECT_EQ(module.GetJumpsRemaining(), 1u);
        }
        EXPECT_TRUE(module.Jump());
        EXPECT_EQ(module.Jump(), !wait);
        EXPECT_FALSE(module.Jump());
    }
}

TEST(Wave14Platformer_TraversesTheAuthoredCoinRouteAndFramesTheGate)
{
    WindpostLevel level;
    auto& module = level.module;
    ASSERT_TRUE(module.OnLoad(&level.context));
    level.ClimbFirstPlatform();
    EXPECT_EQ(module.GetState().coins, 2u);
    EXPECT_FALSE(module.GetState().checkpointActive);
    EXPECT_FALSE(module.ReachFinish());
    module.SetMoveInput(1.0f);
    module.SetSprintInput(true);
    module.RequestJump();
    StepWindpost(module, 68);
    ASSERT_TRUE(module.GetState().grounded);
    EXPECT_NEAR(module.GetState().y, 4.55f, 0.01f);
    EXPECT_TRUE(module.GetState().checkpointActive);
    EXPECT_EQ(module.GetCoinsRemaining(), 0u);
    EXPECT_EQ(module.GetState().lives, 3u);
    StepWindpost(module, 90);
    EXPECT_TRUE(module.GetState().finished);
    EXPECT_EQ(module.GetState().deaths, 0u);
    const auto camera = level.Find("Main Camera");
    ASSERT_TRUE(camera != entt::null);
    const auto* view = level.world.GetComponent<Transform>(camera);
    ASSERT_TRUE(view != nullptr);
    EXPECT_NEAR(view->position.x, 18.0f, 0.4f);
    for (const char* name : {"Coin 1", "Coin 2", "Coin 3"})
    {
        const auto id = level.Find(name);
        ASSERT_TRUE(id != entt::null);
        const auto* coin = level.world.GetComponent<MeshRenderer>(id);
        ASSERT_TRUE(coin != nullptr);
        EXPECT_FALSE(coin->visible);
    }
}

TEST(Wave14Platformer_BootPivotsFollowThePlayerAndHideOnLastLife)
{
    WindpostLevel level;
    auto& module = level.module;
    ASSERT_TRUE(module.OnLoad(&level.context));
    const auto left = level.Find("Windpost Left Boot");
    const auto right = level.Find("Windpost Right Boot");
    const auto camera = level.Find("Main Camera");
    ASSERT_TRUE(left != entt::null && right != entt::null && camera != entt::null);
    module.SetMoveInput(1.0f);
    module.OnResize(600, 1000);
    StepWindpost(module, 20);
    ASSERT_TRUE(module.GetState().grounded);
    const auto* a = level.world.GetComponent<Transform>(left);
    const auto* b = level.world.GetComponent<Transform>(right);
    const auto* view = level.world.GetComponent<Transform>(camera);
    ASSERT_TRUE(a && b && view);
    EXPECT_NEAR(a->position.x, module.GetState().x - 0.101f, 0.001f);
    EXPECT_NEAR(b->position.x, module.GetState().x + 0.101f, 0.001f);
    EXPECT_NEAR(a->position.y - 0.455f, 0.05f, 0.001f);
    EXPECT_NEAR(view->position.x, module.GetState().x + 1.89f, 0.001f);
    EXPECT_TRUE(std::abs(a->rotation.z) > 1.0f);
    EXPECT_NEAR(a->rotation.z, -b->rotation.z, 0.001f);

    module.HitHazard();
    module.HitHazard();
    module.HitHazard();
    StepWindpost(module, 1);
    for (const auto id : {left, right})
    {
        const auto* boot = level.world.GetComponent<MeshRenderer>(id);
        ASSERT_TRUE(boot != nullptr);
        EXPECT_FALSE(boot->visible);
    }
    module.RestartLevel();
    StepWindpost(module, 20);
    EXPECT_TRUE(level.world.GetComponent<MeshRenderer>(left)->visible);
    EXPECT_TRUE(level.world.GetComponent<MeshRenderer>(right)->visible);
    module.OnUnload();
    EXPECT_EQ(level.world.GetEntityCount(), std::size_t{0});
}
