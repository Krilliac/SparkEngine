#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "../Templates/Blank3D/Source/GameModule.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"

#include <chrono>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    constexpr float BadFloat = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinity = std::numeric_limits<float>::infinity();
    constexpr const char* ArenaPath = "Scenes/Arena.sparkscene";

    // Stage just the scene so opt-in smoke markers never land in the template package.
    struct TemplateProject
    {
        fs::path previous = fs::current_path();
        fs::path root =
            fs::temp_directory_path() /
            ("spark-w4-sdk-a-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        World world;
        InputManager input;
        EngineContext context;
        Spark::ITemplateSceneService* scene = context.GetTemplateSceneService();

        explicit TemplateProject(const char* name = "FPSStarter", const char* path = ArenaPath)
        {
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Could not create temporary template project");
            }
            fs::create_directory(root / "Scenes");
            fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / name / path, root / path);
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(root);
        }

        ~TemplateProject()
        {
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }

        Spark::TemplateSceneSessionId LoadArena()
        {
            const auto id = scene->OpenSession("FPSStarter");
            ASSERT_TRUE(scene->LoadSceneFromCandidates(id, &ArenaPath, 1));
            return id;
        }

        Spark::TemplateEntityId AddSprite(Spark::TemplateSceneSessionId id)
        {
            const auto hud =
                scene->CreateHudSprite(id, "Test sprite", "sheet.png", Spark::MakeTemplateSheetCell(0, 0), {});
            ASSERT_NE(hud, Spark::InvalidTemplateEntity);
            return hud;
        }

        template <class T> T& Component(Spark::TemplateEntityId id)
        {
            ASSERT_NE(id, Spark::InvalidTemplateEntity);
            auto* component = world.GetComponent<T>(static_cast<EntityID>(id));
            ASSERT_TRUE(component != nullptr);
            return *component;
        }

        template <class T> T& Named(const char* name)
        {
            for (const auto entity : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(entity)->name == name)
                {
                    return Component<T>(static_cast<Spark::TemplateEntityId>(entity));
                }
            }
            throw std::runtime_error(std::string("Missing scene entity ") + name);
        }

        void StageWrongStartup()
        {
            fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/EmptyProject/Scenes/RuntimePreview.sparkscene",
                          root / "Startup.sparkscene");
        }
    };
} // namespace

TEST(Wave4PublicSdkA_SheetCellClampsBothAxes)
{
    constexpr auto bottomRight = Spark::MakeTemplateSheetCell(100, 3);
    static_assert(bottomRight.u0 == 2.0f * Spark::TemplateRuntimeSheetCellUv);
    EXPECT_EQ(bottomRight.v0, bottomRight.u0);
    EXPECT_NEAR(bottomRight.u1, 1.0f, 0.0001f);
    EXPECT_NEAR(bottomRight.v1, 1.0f, 0.0001f);
    EXPECT_EQ(Spark::MakeTemplateSheetCell(0, 1).u0, 0.0f);
}

TEST(Wave4PublicSdkA_ProjectRootBelongsToLoadedSession)
{
    TemplateProject f;
    const auto id = f.scene->OpenSession("Root");
    EXPECT_TRUE(f.scene->GetProjectRootUtf8(id).empty());
    ASSERT_TRUE(f.scene->LoadSceneFromCandidates(id, &ArenaPath, 1));
    const auto path = fs::current_path().generic_u8string();
    const std::string expected(reinterpret_cast<const char*>(path.data()), path.size());
    const auto root = f.scene->GetProjectRootUtf8(id);
    fs::current_path(f.root / "Scenes");
    const auto other = f.scene->OpenSession("Other");
    EXPECT_EQ(root, expected);
    EXPECT_EQ(f.scene->GetProjectRootUtf8(id), expected);
    EXPECT_TRUE(f.scene->GetProjectRootUtf8(other).empty());
    f.scene->CloseSession(id);
    EXPECT_TRUE(f.scene->GetProjectRootUtf8(id).empty());
    f.scene->CloseSession(other);
}

TEST(Wave4PublicSdkA_ControllerSpeedPreservesOutputOnFailure)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto player = f.scene->FindEntity(id, "Player");
    const auto camera = f.scene->FindEntity(id, "Main Camera");
    EXPECT_TRUE(f.scene->HasCharacterController(id, player));
    EXPECT_FALSE(f.scene->HasCharacterController(id, camera));
    auto& controller = f.Component<CharacterControllerComponent>(player);
    controller.moveSpeed = 7.5f;
    float speed = -1.0f;
    ASSERT_TRUE(f.scene->GetCharacterMoveSpeed(id, player, speed));
    EXPECT_EQ(speed, 7.5f);
    controller.moveSpeed = BadFloat;
    EXPECT_FALSE(f.scene->GetCharacterMoveSpeed(id, player, speed));
    EXPECT_FALSE(f.scene->GetCharacterMoveSpeed(id, camera, speed));
    EXPECT_EQ(speed, 7.5f);
}

TEST(Wave4PublicSdkA_VisibilityUpdatesBothRenderers)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto hud = f.AddSprite(id);
    auto& sprite = f.Component<SpriteRenderer>(hud);
    ASSERT_TRUE(f.scene->SetEntityVisible(id, hud, false));
    EXPECT_FALSE(sprite.visible);
    auto& mesh = f.world.AddComponent<MeshRenderer>(static_cast<EntityID>(hud));
    mesh.visible = false;
    EXPECT_TRUE(f.scene->SetEntityVisible(id, hud, true));
    EXPECT_TRUE(mesh.visible);
    EXPECT_TRUE(sprite.visible);
    EXPECT_FALSE(f.scene->SetEntityVisible(id, f.scene->FindEntity(id, "Main Camera"), false));
}

TEST(Wave4PublicSdkA_EmissiveRejectsNonFiniteAndClampsNegative)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto target = f.scene->FindEntity(id, "Damageable Target");
    const auto& mesh = f.Component<MeshRenderer>(target);
    ASSERT_TRUE(f.scene->SetEntityEmissive(id, target, 3.5f));
    EXPECT_FALSE(f.scene->SetEntityEmissive(id, target, BadFloat));
    EXPECT_FALSE(f.scene->SetEntityEmissive(id, target, -Infinity));
    EXPECT_EQ(mesh.emissive, 3.5f);
    EXPECT_TRUE(f.scene->SetEntityEmissive(id, target, -2.5f));
    EXPECT_EQ(mesh.emissive, 0.0f);
    EXPECT_FALSE(f.scene->SetEntityEmissive(id, f.AddSprite(id), 1.0f));
}

TEST(Wave4PublicSdkA_SpriteUvRejectsEachNonFiniteCoordinate)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto hud = f.AddSprite(id);
    const auto& sprite = f.Component<SpriteRenderer>(hud);
    constexpr auto cell = Spark::MakeTemplateSheetCell(2, 1);
    ASSERT_TRUE(f.scene->SetSpriteUvRect(id, hud, cell));
    EXPECT_FALSE(f.scene->SetSpriteUvRect(id, hud, {BadFloat, 0, 1, 1}));
    EXPECT_FALSE(f.scene->SetSpriteUvRect(id, hud, {0, Infinity, 1, 1}));
    EXPECT_FALSE(f.scene->SetSpriteUvRect(id, hud, {0, 0, BadFloat, 1}));
    EXPECT_FALSE(f.scene->SetSpriteUvRect(id, hud, {0, 0, 1, -Infinity}));
    EXPECT_EQ(sprite.sourceRect.x, cell.u0);
    EXPECT_EQ(sprite.sourceRect.y, cell.v0);
    EXPECT_EQ(sprite.sourceRect.z, cell.u1);
    EXPECT_EQ(sprite.sourceRect.w, cell.v1);
}

TEST(Wave4PublicSdkA_SpriteColorRejectsEachNonFiniteChannel)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto hud = f.AddSprite(id);
    const auto& sprite = f.Component<SpriteRenderer>(hud);
    const Spark::TemplateColorRgba tint{0.25f, 0.75f, 0.5f, 1.0f};
    ASSERT_TRUE(f.scene->SetSpriteColor(id, hud, tint));
    EXPECT_FALSE(f.scene->SetSpriteColor(id, hud, {Infinity, 0, 0, 0}));
    EXPECT_FALSE(f.scene->SetSpriteColor(id, hud, {0, BadFloat, 0, 0}));
    EXPECT_FALSE(f.scene->SetSpriteColor(id, hud, {0, 0, -Infinity, 0}));
    EXPECT_FALSE(f.scene->SetSpriteColor(id, hud, {0, 0, 0, BadFloat}));
    EXPECT_EQ(sprite.color.x, tint.r);
    EXPECT_EQ(sprite.color.y, tint.g);
    EXPECT_EQ(sprite.color.z, tint.b);
    EXPECT_EQ(sprite.color.w, tint.a);
}

TEST(Wave4PublicSdkA_SpriteMetricsValidateBeforeWriting)
{
    TemplateProject f;
    const auto id = f.LoadArena();
    const auto hud = f.AddSprite(id);
    const auto& sprite = f.Component<SpriteRenderer>(hud);
    ASSERT_TRUE(f.scene->SetSpriteMetrics(id, hud, 640, 320, 40.0f, -2));
    EXPECT_FALSE(f.scene->SetSpriteMetrics(id, hud, 0, 1, 1, 1));
    EXPECT_FALSE(f.scene->SetSpriteMetrics(id, hud, 1, -1, 1, 1));
    for (float invalid : {0.0f, -1.0f, Infinity, BadFloat})
    {
        EXPECT_FALSE(f.scene->SetSpriteMetrics(id, hud, 1, 1, invalid, 1));
    }
    EXPECT_EQ(sprite.textureWidth, 640);
    EXPECT_EQ(sprite.textureHeight, 320);
    EXPECT_EQ(sprite.pixelsPerUnit, 40.0f);
    EXPECT_EQ(sprite.sortingLayer, -2);
}

TEST(Wave4PublicSdkA_ForeignAndClosedSessionsCannotAccessEntities)
{
    TemplateProject f;
    const auto a = f.LoadArena();
    const auto b = f.LoadArena();
    const auto player = f.scene->FindEntity(a, "Player");
    const auto target = f.scene->FindEntity(a, "Damageable Target");
    const auto hud = f.AddSprite(a);
    f.scene->CloseSession(b);
    const auto c = f.LoadArena();
    ASSERT_TRUE(f.scene->IsSessionActive(c));
    for (auto other : {b, c})
    {
        float speed = -1.0f;
        EXPECT_FALSE(f.scene->HasCharacterController(other, player));
        EXPECT_FALSE(f.scene->GetCharacterMoveSpeed(other, player, speed));
        EXPECT_EQ(speed, -1.0f);
        EXPECT_FALSE(f.scene->SetEntityVisible(other, target, false));
        EXPECT_FALSE(f.scene->SetEntityEmissive(other, target, 3));
        EXPECT_FALSE(f.scene->SetSpriteUvRect(other, hud, {}));
        EXPECT_FALSE(f.scene->SetSpriteColor(other, hud, {}));
        EXPECT_FALSE(f.scene->SetSpriteMetrics(other, hud, 1, 1, 1, 1));
    }
    EXPECT_TRUE(f.scene->HasCharacterController(a, player));
    EXPECT_TRUE(f.scene->SetEntityVisible(a, target, false));
    EXPECT_FALSE(f.Component<MeshRenderer>(target).visible);
    EXPECT_EQ(f.Component<SpriteRenderer>(hud).textureWidth, static_cast<int>(Spark::TemplateRuntimeSheetSize));
    f.context.SetWorld(nullptr);
    EXPECT_TRUE(f.scene->GetProjectRootUtf8(a).empty());
    EXPECT_FALSE(f.scene->SetEntityVisible(a, target, true));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave4PublicSdkA_InputEdgesAreLatchedForOneUpdate)
{
    TemplateProject f;
    f.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::F1, 0);
    f.input.HandleMessage(WM_RBUTTONDOWN, 0, 0);
    f.input.Update();
    EXPECT_TRUE(f.scene->WasKeyPressed(Spark::TemplateKey::F1));
    EXPECT_TRUE(f.scene->IsMouseButtonDown(1));
    EXPECT_TRUE(f.scene->WasMouseButtonPressed(1));
    f.input.Update();
    EXPECT_FALSE(f.scene->WasKeyPressed(Spark::TemplateKey::F1));
    EXPECT_TRUE(f.scene->IsMouseButtonDown(1));
    EXPECT_FALSE(f.scene->WasMouseButtonPressed(1));
    f.input.HandleMessage(WM_RBUTTONUP, 0, 0);
    EXPECT_FALSE(f.scene->IsMouseButtonDown(1));
    EXPECT_FALSE(f.scene->WasKeyPressed(-1));
    EXPECT_FALSE(f.scene->IsMouseButtonDown(-1));
    EXPECT_FALSE(f.scene->WasMouseButtonPressed(-1));
}

TEST(Wave4PublicSdkA_MouseDeltaAndCaptureFollowInput)
{
    TemplateProject f;
    f.input.HandleMessage(WM_MOUSEMOVE, 0, (40 << 16) | 10);
    f.input.Update();
    f.input.HandleMessage(WM_MOUSEMOVE, 0, (30 << 16) | 25);
    f.input.Update();
    int dx = 0;
    int dy = 0;
    f.scene->GetMouseDelta(dx, dy);
    EXPECT_EQ(dx, 15);
    EXPECT_EQ(dy, -10);
    f.scene->SetMouseCaptured(true);
    EXPECT_TRUE(f.input.IsMouseCaptured());
    EXPECT_TRUE(f.scene->IsMouseCaptured());
    f.scene->SetMouseCaptured(false);
    EXPECT_FALSE(f.input.IsMouseCaptured());
    EXPECT_FALSE(f.scene->IsMouseCaptured());
}

TEST(Wave4PublicSdkA_DetachedInputHasNeutralState)
{
    TemplateProject f;
    f.input.HandleMessage(WM_KEYDOWN, 'A', 0);
    f.input.HandleMessage(WM_RBUTTONDOWN, 0, 0);
    f.input.Update();
    f.context.SetInput(nullptr);
    EXPECT_FALSE(f.scene->WasKeyPressed('A'));
    EXPECT_FALSE(f.scene->IsMouseButtonDown(1));
    EXPECT_FALSE(f.scene->WasMouseButtonPressed(1));
    f.scene->SetMouseCaptured(true);
    EXPECT_FALSE(f.scene->IsMouseCaptured());
    EXPECT_FALSE(f.input.IsMouseCaptured());
    int dx = 1;
    int dy = -2;
    f.scene->GetMouseDelta(dx, dy);
    EXPECT_EQ(dx, 0);
    EXPECT_EQ(dy, 0);
}

TEST(Wave4PublicSdkA_Blank3DFallsBackMovesAndReloadsWithoutLeaking)
{
    TemplateProject f("Blank3D", "Scenes/Default.sparkscene");
    f.StageWrongStartup();
    const auto host = f.world.CreateEntity("Main Camera");
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{16});
    const auto start = module.GetCameraState();
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    f.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::F1, 0);
    module.OnUpdate(0.25f);
    EXPECT_GT(module.GetCameraState().z, start.z);
    EXPECT_FALSE(module.IsControlsLegendVisible());
    module.OnResize(800, 600);
    module.OnRender();
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{16});
    EXPECT_EQ(module.GetCameraState().z, start.z);
    module.OnUnload();
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(f.world.GetRegistry().valid(host));
}

TEST(Wave4PublicSdkA_FpsHeadlessPreservesTargetBoundsAndControllerSpeed)
{
    TemplateProject f;
    f.StageWrongStartup();
    FPSStarterModule module;
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{27});
    EXPECT_TRUE(module.IsTargetUnderCrosshair());
    auto& player = f.Named<Transform>("Player");
    const auto start = player.position.z;
    f.Named<CharacterControllerComponent>("Player").moveSpeed = 2.0f;
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    module.OnUpdate(0.25f);
    EXPECT_NEAR(player.position.z, start + 0.5f, 0.001f);
    module.ResetRound();
    EXPECT_EQ(player.position.z, start);
    EXPECT_NEAR(f.Named<Transform>("Damageable Target").scale.y, 2.6f, 0.001f);
    EXPECT_TRUE(module.IsTargetUnderCrosshair());
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave4PublicSdkA_FpsWithoutInputStillUpdatesTargetVisibility)
{
    TemplateProject f;
    f.context.SetInput(nullptr);
    FPSStarterModule module;
    ASSERT_TRUE(module.OnLoad(&f.context));
    const auto& target = f.Named<MeshRenderer>("Damageable Target");
    for (int shot = 0; shot < 4; ++shot)
    {
        ASSERT_TRUE(module.TryFire());
        module.OnUpdate(0.25f);
    }
    EXPECT_TRUE(module.HasWonRound());
    EXPECT_FALSE(target.visible);
    module.ResetRound();
    EXPECT_TRUE(target.visible);
    EXPECT_TRUE(module.IsTargetUnderCrosshair());
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave4PublicSdkA_MmoInputUpdatesFactionChatAndPlayerMesh)
{
    TemplateProject f("MMOStarter", "Scenes/Frontier.sparkscene");
    f.StageWrongStartup();
    MMOStarterModule module;
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{19});
    auto& player = f.Named<Transform>("Local Player");
    const auto start = player.position.z;
    auto& mesh = f.Named<MeshRenderer>("Local Player");
    mesh.worldMatrixDirty = false;
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    f.input.HandleMessage(WM_KEYDOWN, '2', 0);
    f.input.HandleMessage(WM_KEYDOWN, 'T', 0);
    module.OnUpdate(0.1f);
    module.OnUpdate(0.1f);
    EXPECT_GT(player.position.z, start);
    EXPECT_NEAR(player.scale.y, 2.8f, 0.001f);
    EXPECT_TRUE(mesh.worldMatrixDirty);
    EXPECT_TRUE(module.GetState().faction == MMOStarterFaction::Ember);
    EXPECT_NEAR(mesh.emissive, 0.2f, 0.001f);
    EXPECT_EQ(module.GetChatLog().size(), size_t{1});
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave4PublicSdkA_ArenaInputMovesBothPlayersAndRestoresRespawn)
{
    TemplateProject f("MultiplayerArena");
    f.StageWrongStartup();
    MultiplayerArenaModule module;
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{26});
    auto& cyan = f.Named<Transform>("Cyan Player");
    auto& magenta = f.Named<Transform>("Magenta Player");
    const auto cyanStart = cyan.position.x;
    const auto magentaStart = magenta.position.x;
    EXPECT_FALSE(f.Named<MeshRenderer>("Shield Pickup").visible);
    module.OnUpdate(0.1f);
    module.OnUpdate(5.0f);
    EXPECT_TRUE(f.Named<MeshRenderer>("Shield Pickup").visible);
    f.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    f.input.HandleMessage(WM_KEYDOWN, 'J', 0);
    module.OnUpdate(0.1f);
    EXPECT_GT(cyan.position.x, cyanStart);
    EXPECT_LT(magenta.position.x, magentaStart);
    f.input.HandleMessage(WM_KEYUP, 'J', 0);
    ASSERT_TRUE(module.RecordElimination(1, 2));
    module.OnUpdate(0.1f);
    EXPECT_FALSE(f.Named<MeshRenderer>("Magenta Player").visible);
    module.OnUpdate(3.0f);
    EXPECT_TRUE(f.Named<MeshRenderer>("Magenta Player").visible);
    EXPECT_EQ(magenta.position.x, magentaStart);
    EXPECT_NEAR(magenta.scale.x, 2.25f, 0.001f);
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave4PublicSdkA_AllTemplatesSupportConstructionWithoutServices)
{
    Blank3DModule blank;
    FPSStarterModule fps;
    MMOStarterModule mmo;
    MultiplayerArenaModule arena;
    Spark::IModule* modules[] = {&blank, &fps, &mmo, &arena};
    for (auto* module : modules)
    {
        ASSERT_TRUE(module->OnLoad(nullptr));
        module->OnUpdate(0.125f);
        module->OnResize(1024, 768);
        module->OnRender();
        module->OnImGui();
        EXPECT_FALSE(module->SupportsHotReload());
    }
    // The service-free update advances the clock. Unloading clears it for the next project.
    EXPECT_EQ(blank.GetFrameCount(), uint64_t{1});
    EXPECT_EQ(blank.GetElapsedSeconds(), 0.125f);
    for (auto* module : modules)
    {
        module->OnUnload();
    }
    EXPECT_EQ(blank.GetFrameCount(), uint64_t{0});
    EXPECT_EQ(blank.GetElapsedSeconds(), 0.0f);
    EXPECT_FALSE(fps.IsTargetUnderCrosshair());
    EXPECT_FALSE(mmo.CanPlay());
    EXPECT_TRUE(arena.GetPlayers().empty());
}

TEST(Wave4PublicSdkA_MouseButtonOutOfBoundsFailsClosed)
{
    TemplateProject f("FPSStarter");
    auto* scene = f.context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);
    EXPECT_FALSE(scene->IsMouseButtonDown(-1));
    EXPECT_FALSE(scene->IsMouseButtonDown(3));
    EXPECT_FALSE(scene->IsMouseButtonDown((std::numeric_limits<int>::max)()));
    EXPECT_FALSE(scene->WasMouseButtonPressed(-1));
    EXPECT_FALSE(scene->WasMouseButtonPressed(3));
    EXPECT_FALSE(scene->WasMouseButtonPressed((std::numeric_limits<int>::max)()));
}
