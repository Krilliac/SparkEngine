#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/World/TimeOfDaySystem.h"
#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Command/RTSCommandSystem.h"
#include "../GameModules/SparkGameRTS/Source/Core/RTSEngineSystems.h"
#include "../GameModules/SparkGameRTS/Source/Demo/RTSDemoPresentation.h"
#include "../GameModules/SparkGameRTS/Source/FogOfWar/RTSFogOfWarSystem.h"
#include "../GameModules/SparkGameRTS/Source/Match/RTSMatchSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Simulation/RTSSkirmishSimulation.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#endif
#include <Spark/IStateValidation.h>
#include <Spark/ITemplateSceneService.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    constexpr Spark::TemplateTransform Pose{1, 2, 3, 4, 5, 6, 1, 1, 1};
    constexpr float NotFinite = std::numeric_limits<float>::quiet_NaN();

    struct MatchDirectory
    {
        fs::path previous = fs::current_path();
        fs::path root = fs::temp_directory_path() /
                        ("spark-w5-rts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::string directory = Spark::SaveSystem::GetInstance().GetSaveDirectory();

        MatchDirectory()
        {
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Could not create the temporary RTS project");
            }
            fs::current_path(root);
        }

        ~MatchDirectory()
        {
            Spark::SaveSystem::GetInstance().SetSaveDirectory(directory);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }
    };

    struct LiveScene
    {
        World world;
        EngineContext context;
        Spark::ITemplateSceneService& service = *context.GetTemplateSceneService();
        Spark::TemplateSceneSessionId session;

        LiveScene()
        {
            context.SetWorld(&world);
            session = service.OpenLiveWorldSession("TestRTS");
        }

        Spark::TemplateEntityId Prop()
        {
            return service.CreateMeshProp(session, "Body", "__spark_primitive_Cube.obj", Pose);
        }
    };

#ifdef SPARK_TEST_HAS_IMGUI
    struct Battlefield
    {
        World world;
        EngineContext context;
        RTS::RTSUnitSystem units;
        RTS::RTSBuildingSystem buildings;
        RTS::RTSResourceSystem resources;
        RTS::RTSCommandSystem commands;
        RTS::RTSFogOfWarSystem fog;
        RTS::RTSMatchSystem match;
        RTS::RTSSkirmishSimulation simulation;
        RTS::RTSDemoPresentation demo;

        bool Start()
        {
            context.SetWorld(&world);
            return simulation.Initialize(&context, {&units, &buildings, &resources, &commands, &fog, &match}) &&
                   demo.Initialize(&context, &units, &buildings, &resources, &commands, &fog, &match, &simulation);
        }

        EntityID Find(std::string_view name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }

        ~Battlefield() { demo.Shutdown(); }
    };
#endif

    template <typename Renderer> void CheckTint(const Renderer& mesh, Spark::TemplateColorRgba expected)
    {
        if constexpr (requires { mesh.baseColorTint.x; })
        {
            EXPECT_NEAR(mesh.baseColorTint.x, expected.r, 0.001f);
            EXPECT_NEAR(mesh.baseColorTint.y, expected.g, 0.001f);
            EXPECT_NEAR(mesh.baseColorTint.z, expected.b, 0.001f);
            EXPECT_NEAR(mesh.baseColorTint.w, expected.a, 0.001f);
        }
    }

    // Capture the actual host callback without changing the process-wide detector.
    struct RuleContext final : EngineContext, Spark::IStateValidation
    {
        Spark::StateCheckFn check;
        Spark::IStateValidation* GetStateValidation() override { return this; }
        bool AddRule(std::string_view, std::string_view, Spark::StateViolationSeverity, Spark::StateCheckFn fn) override
        {
            check = std::move(fn);
            return true;
        }
        void RemoveRulesByCategory(std::string_view) override { check = {}; }
    };
} // namespace

TEST(Wave5PublicSdkRts_LiveSessionRequiresWorldAndName)
{
    static_assert(SPARK_SDK_VERSION >= 15 && Spark::EngineContextVirtualCount == 99);
    World world;
    EngineContext context;
    auto* service = context.GetTemplateSceneService();
    EXPECT_EQ(service->OpenLiveWorldSession("RTS"), Spark::InvalidTemplateSceneSession);
    context.SetWorld(&world);
    EXPECT_EQ(service->OpenLiveWorldSession(""), Spark::InvalidTemplateSceneSession);
    EXPECT_EQ(service->OpenLiveWorldSession("bad\nname"), Spark::InvalidTemplateSceneSession);
    const auto id = service->OpenLiveWorldSession("RTS");
    EXPECT_TRUE(service->IsSessionActive(id));
    EXPECT_FALSE(service->GetProjectRootUtf8(id).empty());
    EXPECT_EQ(service->GetOwnedEntityCount(id), size_t{0});
    EXPECT_FALSE(service->LoadSceneFromCandidates(id, nullptr, 0));
}

TEST(Wave5PublicSdkRts_ClosePreservesForeignEntitiesAndOtherSessions)
{
    LiveScene f;
    const auto original = f.world.CreateEntity("Body");
    f.world.AddComponent<Transform>(original);
    const auto own = f.Prop();
    const auto other = f.service.OpenLiveWorldSession("Other");
    const auto foreign = f.service.CreateMeshProp(other, "Foreign", "mesh.obj", Pose);
    EXPECT_EQ(f.service.FindEntity(f.session, "Body"), own);
    EXPECT_EQ(f.service.FindEntity(f.session, "Foreign"), Spark::InvalidTemplateEntity);
    EXPECT_FALSE(f.service.HasTransform(f.session, static_cast<uint32_t>(original)));
    EXPECT_FALSE(f.service.SetMeshPropAsset(f.session, foreign, "changed.obj"));
    EXPECT_FALSE(f.service.SetEntityColorTint(f.session, foreign, {1, 1, 1, 1}));
    EXPECT_FALSE(f.service.DestroyOwnedEntity(f.session, foreign));
    f.service.CloseSession(f.session);
    EXPECT_TRUE(f.world.GetRegistry().valid(original));
    EXPECT_TRUE(f.service.HasMeshRenderer(other, foreign));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{2});
}

TEST(Wave5PublicSdkRts_DetachRetiresOldWorldBeforeReplacement)
{
    World next;
    LiveScene f;
    ASSERT_NE(f.Prop(), Spark::InvalidTemplateEntity);
    f.context.SetWorld(&next);
    EXPECT_FALSE(f.service.IsSessionActive(f.session));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_EQ(f.Prop(), Spark::InvalidTemplateEntity);
    EXPECT_EQ(next.GetEntityCount(), size_t{0});
}

TEST(Wave5PublicSdkRts_MeshMutationsAndFiniteChecks)
{
    LiveScene f;
    auto bad = Pose;
    bad.scaleY = NotFinite;
    EXPECT_EQ(f.service.CreateMeshProp(f.session, "Bad", "bad.obj", bad), Spark::InvalidTemplateEntity);
    const auto id = f.Prop();
    ASSERT_TRUE(f.service.HasMeshRenderer(f.session, id));
    auto& mesh = *f.world.GetComponent<MeshRenderer>(static_cast<EntityID>(id));
    EXPECT_TRUE(mesh.visible && mesh.worldMatrixDirty);
    mesh.worldMatrixDirty = false;
    EXPECT_TRUE(f.service.SetMeshPropAsset(f.session, id, "new.obj"));
    EXPECT_EQ(mesh.meshPath, std::string("new.obj"));
    EXPECT_TRUE(mesh.worldMatrixDirty);
    EXPECT_TRUE(f.service.SetEntityVisible(f.session, id, false));
    EXPECT_FALSE(mesh.visible);
    EXPECT_TRUE(f.service.SetEntityEmissive(f.session, id, 2.0f));
    EXPECT_NEAR(mesh.emissive, 2.0f, 0.001f);
    EXPECT_TRUE(f.service.SetEntityColorTint(f.session, id, {0.2f, 0.4f, 0.7f, 1}));
    EXPECT_FALSE(f.service.SetEntityColorTint(f.session, id, {1, 1, 1, NotFinite}));
    CheckTint(mesh, {0.2f, 0.4f, 0.7f, 1});
    EXPECT_FALSE(f.service.SetTransform(f.session, id, bad));
    Spark::TemplateTransform out{};
    ASSERT_TRUE(f.service.GetTransform(f.session, id, out));
    EXPECT_NEAR(out.scaleY, 1.0f, 0.001f);
    out.posZ = 20.0f;
    mesh.worldMatrixDirty = false;
    EXPECT_TRUE(f.service.SetTransform(f.session, id, out));
    EXPECT_TRUE(mesh.worldMatrixDirty);
}

TEST(Wave5PublicSdkRts_DestroyRejectsStaleAndRecycledHandles)
{
    LiveScene f;
    const auto prop = f.Prop();
    EXPECT_TRUE(f.service.DestroyOwnedEntity(f.session, prop));
    EXPECT_FALSE(f.service.DestroyOwnedEntity(f.session, prop));
    const auto lost = f.Prop();
    f.world.DestroyEntity(static_cast<EntityID>(lost));
    const auto replacement = f.world.CreateEntity("Other");
    EXPECT_FALSE(f.service.HasTransform(f.session, lost));
    EXPECT_EQ(f.service.GetOwnedEntityCount(f.session), size_t{0});
    f.service.CloseSession(f.session);
    EXPECT_TRUE(f.world.GetRegistry().valid(replacement));
}

TEST(Wave5PublicSdkRts_CameraValidationAndSessionLocalPromotion)
{
    LiveScene f;
    const auto external = f.world.CreateEntity("External");
    f.world.AddComponent<Camera>(external).isMainCamera = true;
    const auto create = [&](float fov, float nearPlane, float farPlane)
    { return f.service.CreateMainCamera(f.session, "View", Pose, fov, nearPlane, farPlane); };
    const auto first = create(52, 0.5f, 1200);
    ASSERT_TRUE(f.service.HasCamera(f.session, first));
    EXPECT_EQ(create(1, 1, 2), Spark::InvalidTemplateEntity);
    EXPECT_EQ(create(179, 1, 2), Spark::InvalidTemplateEntity);
    EXPECT_EQ(create(60, 0, 2), Spark::InvalidTemplateEntity);
    EXPECT_EQ(create(60, 2, 2), Spark::InvalidTemplateEntity);
    EXPECT_EQ(create(60, 1, NotFinite), Spark::InvalidTemplateEntity);
    EXPECT_TRUE(f.world.GetComponent<Camera>(static_cast<EntityID>(first))->isMainCamera);
    const auto second = create(60, 1, 5);
    ASSERT_TRUE(f.service.HasCamera(f.session, second));
    EXPECT_FALSE(f.world.GetComponent<Camera>(static_cast<EntityID>(first))->isMainCamera);
    EXPECT_TRUE(f.world.GetComponent<Camera>(static_cast<EntityID>(second))->isMainCamera);
    EXPECT_TRUE(f.world.GetComponent<Camera>(external)->isMainCamera);
}

TEST(Wave5PublicSdkRts_LiveCameraRelativeSprite)
{
    LiveScene f;
    const auto camera = f.service.CreateMainCamera(f.session, "HUD", {1, 2, 3, 0, 0, 0, 1, 1, 1}, 60, 1, 100);
    const auto sprite = f.service.CreateHudSprite(f.session, "Label", "label.png", {0, 0, 1, 1}, {1, 1, 1, 1});
    ASSERT_TRUE(f.service.PlaceHudSprite(f.session, camera, sprite, 2, 3, 5, 6, 7));
    Spark::TemplateTransform out{};
    ASSERT_TRUE(f.service.GetTransform(f.session, sprite, out));
    EXPECT_NEAR(out.posX, 3, 0.001f);
    EXPECT_NEAR(out.posY, 5, 0.001f);
    EXPECT_NEAR(out.posZ, 8, 0.001f);
    EXPECT_NEAR(out.scaleY, 7, 0.001f);
    EXPECT_TRUE(f.service.SetSpriteMetrics(f.session, sprite, 32, 48, 1, 2));
    EXPECT_TRUE(f.service.SetSpriteColor(f.session, sprite, {1, 0, 0, 1}));
    EXPECT_TRUE(f.service.SetEntityVisible(f.session, sprite, false));
    EXPECT_EQ(f.service.GetOwnedEntityCount(f.session), size_t{2});
    f.service.CloseSession(f.session);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave5PublicSdkRts_BuiltinRulesScanRealEcsAndCopyNames)
{
    using Kind = Spark::BuiltinStateRuleKind;
    RuleContext context;
    auto* service = context.GetTemplateSceneService();
    EXPECT_FALSE(service->AddBuiltinStateRule("bad", "RTS", 255, Kind::IdleAIHasTarget));
    EXPECT_FALSE(service->AddBuiltinStateRule("bad", "RTS", 1, static_cast<Kind>(255)));
    World world;
    const auto dead = world.CreateEntity("Dead");
    world.AddComponent<HealthComponent>(dead).isDead = true;
    world.AddComponent<AIComponent>(dead).state = AIComponent::State::Combat;
    world.AddComponent<RigidBodyComponent>(dead).type = RigidBodyComponent::Type::Dynamic;
    const auto idle = world.CreateEntity("Idle");
    auto& ai = world.AddComponent<AIComponent>(idle);
    ai.state = AIComponent::State::Idle;
    ai.targetEntity = dead;
    for (const auto kind : {Kind::DeadAIStillInCombat, Kind::IdleAIHasTarget, Kind::DeadEntityHasDynamicRigidBody})
    {
        std::string name = "RTS.Test";
        ASSERT_TRUE(service->AddBuiltinStateRule(name, "RTS", 1, kind));
        name.clear();
        std::vector<Spark::StateViolation> violations;
        context.check(world, violations);
        ASSERT_TRUE(violations.size() == 1);
        EXPECT_EQ(violations[0].ruleName, std::string("RTS.Test"));
        EXPECT_TRUE(violations[0].severity == Spark::StateViolationSeverity::Error);
        EXPECT_EQ(violations[0].entityId, static_cast<uint32_t>(kind == Kind::IdleAIHasTarget ? idle : dead));
    }
}

TEST(Wave5PublicSdkRts_TimeAndReplayResolveCurrentServices)
{
    LiveScene f;
    EXPECT_FALSE(f.service.SetTimeOfDay(12));
    f.service.StopReplayPlayback();
    Spark::ReplaySystem replay;
    f.context.RegisterSystem(&replay);
    replay.StartPlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Playing);
    f.service.StopReplayPlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);
    auto& time = Spark::TimeOfDaySystem::GetInstance();
    const auto previous = time.GetTimeOfDay();
    f.context.RegisterSystem(&time);
    EXPECT_TRUE(f.service.SetTimeOfDay(11.5f));
    EXPECT_FALSE(f.service.SetTimeOfDay(NotFinite));
    EXPECT_NEAR(time.GetTimeOfDay(), 11.5f, 0.001f);
    time.SetTimeOfDay(previous);
}

TEST(Wave5PublicSdkRts_SaveAndLocalizationDelegateToHost)
{
    LiveScene f;
    EXPECT_FALSE(f.service.ConfigureSaveSystem("Saves", 3));
    EXPECT_FALSE(f.service.LoadLocalizationLanguage("en", "test.json"));

    MatchDirectory temp;
    auto& saves = Spark::SaveSystem::GetInstance();
    f.context.SetSaveSystem(&saves);
    EXPECT_FALSE(f.service.ConfigureSaveSystem("Invalid", 0));
    EXPECT_TRUE(f.service.ConfigureSaveSystem("SavedMatches", 3));
    EXPECT_EQ(saves.GetSaveDirectory(), std::string("SavedMatches"));
    EXPECT_TRUE(fs::is_directory("SavedMatches"));

    auto& loc = Spark::LocalizationSystem::Get();
    f.context.RegisterSystem(&loc);
    std::ofstream("test.json") << R"({"rts.action":"Rally"})";
    EXPECT_FALSE(f.service.LoadLocalizationLanguage("w5-rts", "../test.json"));
    EXPECT_TRUE(f.service.LoadLocalizationLanguage("w5-rts", "test.json"));
    const auto languages = loc.GetAvailableLanguages();
    EXPECT_TRUE(std::ranges::find(languages, "w5-rts") != languages.end());
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave5PublicSdkRts_PresentationStagesCameraGroundAndAllKitAssets)
{
    Battlefield game;
    const auto existing = game.world.CreateEntity("Existing");
    ASSERT_TRUE(game.Start());
    const auto camera = game.Find("RTS_BattlefieldCamera");
    ASSERT_TRUE(camera != entt::null);
    const auto* lens = game.world.GetComponent<Camera>(camera);
    ASSERT_TRUE(lens && lens->isMainCamera);
    EXPECT_NEAR(lens->fov, 52.0f, 0.001f);
    EXPECT_NEAR(lens->nearPlane, 0.5f, 0.001f);
    EXPECT_NEAR(lens->farPlane, 1200.0f, 0.001f);
    const auto* view = game.world.GetComponent<Transform>(camera);
    ASSERT_TRUE(view != nullptr);
    EXPECT_NEAR(view->position.y, 46.0f, 0.001f);
    EXPECT_NEAR(view->position.x, (26.0f + 29.0f + 25.0f) * 2.5f / 3 - 18, 0.001f);
    EXPECT_NEAR(view->position.z, 27.0f * 2.5f - 42, 0.001f);
    const auto ground = game.Find("RTS_BattlefieldGround");
    ASSERT_TRUE(ground != entt::null);
    const auto* plane = game.world.GetComponent<Transform>(ground);
    ASSERT_TRUE(plane != nullptr);
    constexpr float span = RTS::RTSSkirmishSimulation::MAP_SIZE * 2.5f;
    EXPECT_NEAR(plane->position.x, span * 0.5f, 0.001f);
    EXPECT_NEAR(plane->position.y, -0.05f, 0.001f);
    EXPECT_NEAR(plane->position.z, span * 0.5f, 0.001f);
    EXPECT_NEAR(plane->scale.x, span * 1.4f, 0.001f);
    EXPECT_NEAR(plane->scale.z, span * 1.4f, 0.001f);
    const auto* mesh = game.world.GetComponent<MeshRenderer>(ground);
    ASSERT_TRUE(mesh != nullptr);
    EXPECT_EQ(mesh->meshPath, std::string("__spark_primitive_ground__.obj"));
    CheckTint(*mesh, {0.22f, 0.28f, 0.20f, 1});
    std::set<std::string> kit;
    for (auto id : game.world.GetEntitiesWith<MeshRenderer, Transform>())
    {
        const auto& path = game.world.GetComponent<MeshRenderer>(id)->meshPath;
        if (path.starts_with("Assets/Models/RTS/Kit/"))
        {
            kit.insert(fs::path(path).filename().string());
        }
    }
    const std::set<std::string> expected{"command_center.obj",
                                         "command_center_crimson.obj",
                                         "barracks.obj",
                                         "barracks_crimson.obj",
                                         "rally_flag.obj",
                                         "rally_flag_crimson.obj",
                                         "resource_node.obj",
                                         "unit_marker.obj",
                                         "rts_orbital_uplink_citadel.obj",
                                         "rts_heavy_war_factory.obj",
                                         "rts_shield_dome_projector.obj",
                                         "rts_crystal_extractor.obj"};
    EXPECT_TRUE(kit == expected);
    const auto size = game.world.GetEntityCount();
    game.demo.ResizeViewport(1280, 720);
    game.demo.RenderBattlefield(); // No graphics device in the test host.
    game.demo.SyncKitProps();
    EXPECT_EQ(game.world.GetEntityCount(), size);
    EXPECT_TRUE(game.Find("RTS_BattlefieldCamera") == camera);
    game.demo.Shutdown();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(game.world.GetRegistry().valid(existing));
}

TEST(Wave5PublicSdkRts_UnitBodiesFollowSelectionAndDeath)
{
    Battlefield game;
    ASSERT_TRUE(game.Start());
    const auto flyer = game.units.SpawnUnit(RTS::RTSUnitType::Flyer, RTS::RTSFaction::Sentinel, 12, 15);
    ASSERT_NE(flyer, 0u);
    game.demo.SyncKitProps();
    for (const auto faction : {RTS::RTSFaction::Human, RTS::RTSFaction::Sentinel, RTS::RTSFaction::Swarm})
    {
        const auto ids = game.units.GetUnitsByFaction(faction);
        ASSERT_TRUE(!ids.empty());
        for (const auto id : ids)
        {
            const auto* unit = game.units.GetUnit(id);
            ASSERT_TRUE(unit != nullptr);
            const auto entity = game.Find("RTS_Unit_" + std::to_string(id));
            ASSERT_TRUE(entity != entt::null);
            const auto* mesh = game.world.GetComponent<MeshRenderer>(entity);
            const auto* pose = game.world.GetComponent<Transform>(entity);
            ASSERT_TRUE(mesh && pose);
            const bool block = unit->type == RTS::RTSUnitType::Tank || id == flyer;
            EXPECT_EQ(mesh->meshPath,
                      std::string(block ? "__spark_primitive_Cube.obj" : "__spark_primitive_Cylinder.obj"));
            EXPECT_NEAR(pose->position.x, unit->posX * 2.5f, 0.001f);
            EXPECT_NEAR(pose->position.z, unit->posY * 2.5f, 0.001f);
            if (id == flyer)
            {
                EXPECT_NEAR(pose->position.y, 4.5f, 0.001f);
                CheckTint(*mesh, {0.95f, 0.72f, 0.20f, 1});
            }
            else if (faction == RTS::RTSFaction::Human)
            {
                CheckTint(*mesh, {0.22f, 0.58f, 0.96f, 1});
            }
            else
            {
                CheckTint(*mesh, {0.90f, 0.25f, 0.28f, 1});
            }
        }
    }
    ASSERT_TRUE(!game.commands.GetSelection().empty());
    const auto selected = game.commands.GetSelection().front();
    const auto body = game.Find("RTS_Unit_" + std::to_string(selected));
    const auto camera = game.Find("RTS_BattlefieldCamera");
    ASSERT_TRUE(camera != entt::null);
    const float initialX = game.world.GetComponent<Transform>(camera)->position.x;
    auto* marine = game.units.GetUnitMutable(selected);
    ASSERT_TRUE(marine != nullptr);
    marine->posX += 6.0f;
    game.demo.SyncKitProps();
    EXPECT_NEAR(game.world.GetComponent<Transform>(body)->position.x, marine->posX * 2.5f, 0.001f);
    EXPECT_NEAR(game.world.GetComponent<Transform>(camera)->position.x, initialX + 5.0f, 0.001f);
    const auto aircraft = game.Find("RTS_Unit_" + std::to_string(flyer));
    game.units.KillUnit(flyer);
    marine->state = RTS::RTSUnitState::Dead;
    game.demo.SyncKitProps();
    EXPECT_FALSE(game.world.GetRegistry().valid(body));
    EXPECT_FALSE(game.world.GetRegistry().valid(aircraft));
    game.demo.Shutdown();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
}

TEST(Wave5PublicSdkRts_SnapshotsDoNotDuplicateTransientEntities)
{
    MatchDirectory temp;
    Battlefield game;
    game.world.CreateEntity("Resident");
    ASSERT_TRUE(game.Start());
    const auto expectedCount = game.world.GetEntityCount();
    RTS::RTSEngineSystems bridge;
    ASSERT_TRUE(bridge.Initialize(
        &game.context, {&game.units, &game.buildings, &game.resources, &game.commands, &game.fog, &game.match},
        &game.simulation));
    auto& saves = Spark::SaveSystem::GetInstance();
    saves.SetFileCache(nullptr);
    game.context.SetSaveSystem(&saves);
    ASSERT_TRUE(game.context.GetTemplateSceneService()->ConfigureSaveSystem("Matches", 3));
    ASSERT_TRUE(bridge.SaveMatch("skirmish", &game.demo));
    EXPECT_EQ(game.world.GetEntityCount(), expectedCount);
    ASSERT_TRUE(bridge.LoadMatch("skirmish", &game.demo));
    EXPECT_EQ(game.world.GetEntityCount(), expectedCount);
    EXPECT_TRUE(game.Find("RTS_BattlefieldCamera") != entt::null);
    game.demo.Shutdown();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(game.Find("Resident") != entt::null);
    bridge.Shutdown();
}

TEST(Wave5PublicSdkRts_PresentationRecoversAfterWorldReplacement)
{
    World replacement;
    Battlefield game;
    ASSERT_TRUE(game.Start());
    const auto original = replacement.CreateEntity("Resident");
    game.context.SetWorld(&replacement);
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
    game.demo.SyncKitProps();
    EXPECT_TRUE(replacement.GetEntityCount() > game.units.GetUnitCount());
    game.demo.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_TRUE(replacement.GetRegistry().valid(original));
}
#endif

TEST(Wave5PublicSdkRts_ModuleUsesPublicAndLocalHeadersOnly)
{
    const fs::path root(SPARK_TEST_SOURCE_DIR);
    const auto source = root / "GameModules/SparkGameRTS/Source";
    size_t includes = 0;
    for (const auto& entry : fs::recursive_directory_iterator(source))
    {
        const auto& file = entry.path();
        if (file.extension() != ".h" && file.extension() != ".cpp" && file.extension() != ".hpp")
        {
            continue;
        }
        std::ifstream input(file);
        ASSERT_TRUE(input.good());
        for (std::string line; std::getline(input, line);)
        {
            const auto first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line.compare(first, 8, "#include") != 0)
            {
                continue;
            }
            ++includes;
            const auto start = line.find_first_of("\"<", first + 8);
            ASSERT_TRUE(start != std::string::npos);
            const auto end = line.find_first_of("\">", start + 1);
            ASSERT_TRUE(end != std::string::npos);
            const std::string header = line.substr(start + 1, end - start - 1);
            if (line[start] == '<' && header.find_first_of("/\\") == std::string::npos)
            {
                continue;
            }
            const fs::path path(header);
            EXPECT_FALSE(path.has_root_path() || std::ranges::find(path, "..") != path.end());
            EXPECT_TRUE(fs::is_regular_file(source / path) || fs::is_regular_file(file.parent_path() / path) ||
                        fs::is_regular_file(root / "SparkSDK/Include" / path));
        }
    }
    EXPECT_TRUE(includes > 0);
}
