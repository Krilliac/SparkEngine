#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Core/PlayScene.h"
#include "Engine/ECS/Components.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Input/InputManager.h"
#include "SceneManager/ReflectedSceneSerializer.h"
#include "../SparkAutomation/src/AutomationValidation.h"
#include "../Templates/EmptyProject/Source/GameModule.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

namespace Spark::Core::Lifecycle
{
    // The production lifecycle producer, linked from GameplayLifecycleShared.cpp.
    void CaptureReplayFrame(::World& world, Spark::ReplaySystem& replay, float dt);
} // namespace Spark::Core::Lifecycle

namespace
{
    namespace fs = std::filesystem;
    constexpr const char* PreviewPath = "Scenes/RuntimePreview.sparkscene";

    struct PreviewFixture
    {
        fs::path previous = fs::current_path();
        fs::path root =
            fs::temp_directory_path() /
            ("spark-w3-preview-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        World world;
        InputManager input;
        EngineContext context;
        Spark::ITemplateSceneService* service = context.GetTemplateSceneService();

        PreviewFixture()
        {
            if (!fs::create_directory(root))
                throw std::runtime_error("Could not create disposable preview directory");
            fs::create_directory(root / "Scenes");
            fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/EmptyProject" / PreviewPath, root / PreviewPath);
            fs::current_path(root);
            context.SetWorld(&world);
            context.SetInput(&input);
        }

        ~PreviewFixture()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }

        Spark::TemplateSceneSessionId Load()
        {
            const auto session = service->OpenSession("EmptyProject");
            const char* candidates[] = {"Scenes/Absent.sparkscene", PreviewPath};
            if (!service->LoadSceneFromCandidates(session, candidates, 2))
            {
                service->CloseSession(session);
                return Spark::InvalidTemplateSceneSession;
            }
            return session;
        }
    };

    struct EditorPlayFixture : PreviewFixture
    {
        static constexpr const char* snapshot = "Scenes/Current.sparkscene";
        World authored{World::EntityEventCleanupMode::Suppressed};
        const EntityID camera = authored.CreateEntity("Editor Camera");

        EditorPlayFixture()
        {
            authored.AddComponent<Transform>(camera).position.x = 3.0f;
            authored.AddComponent<Camera>(camera).isMainCamera = true;
        }

        std::string Serialize() const
        {
            std::string data;
            ASSERT_TRUE(Spark::TrySerializeWorld(authored, data));
            return data;
        }

        void Publish(const std::string& data)
        {
            std::ofstream file(snapshot, std::ios::binary);
            file << data;
            file.close();
            ASSERT_TRUE(file.good());
        }

        bool PollAfterInterval()
        {
            // A throttled poll also returns false. Cross the 100 ms read interval before testing rejection.
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            return Spark::PollPlayScene(context);
        }
    };
} // namespace

TEST(Wave34Play_FieldDeltasPreserveSimulationAndSessionOwnership)
{
    EditorPlayFixture f;
    const auto unrelated = f.world.CreateEntity("Host");
    f.Publish(f.Serialize());
    ASSERT_TRUE(Spark::ConfigurePlayScene(f.context, f.snapshot));
    EXPECT_FALSE(Spark::IsPlaySceneActive(f.context));
    const auto session = f.Load();
    ASSERT_NE(session, Spark::InvalidTemplateSceneSession);
    ASSERT_TRUE(Spark::IsPlaySceneActive(f.context));
    EXPECT_FALSE(Spark::ConfigurePlayScene(f.context, PreviewPath));
    ASSERT_EQ(f.service->GetOwnedEntityCount(session), size_t{1});
    const auto camera = f.service->FindEntity(session, "Editor Camera");
    ASSERT_TRUE(f.service->HasCamera(session, camera));
    Spark::TemplateTransform moved{};
    ASSERT_TRUE(f.service->GetTransform(session, camera, moved));
    EXPECT_EQ(moved.posX, 3.0f);
    moved.posX = 45.0f;
    ASSERT_TRUE(f.service->SetTransform(session, camera, moved));
    const auto prop = f.service->CreateMeshProp(session, "Runtime only", "Models/Beacon.obj", moved);
    ASSERT_TRUE(f.service->HasMeshRenderer(session, prop));

    const auto extra = f.authored.CreateEntity("Temporary shot");
    f.authored.AddComponent<Transform>(extra);
    f.authored.AddComponent<Camera>(extra).isMainCamera = false;
    f.Publish(f.Serialize());
    ASSERT_TRUE(f.PollAfterInterval());
    EXPECT_EQ(f.service->GetOwnedEntityCount(session), size_t{3});
    f.authored.DestroyEntity(extra);
    f.Publish(f.Serialize());
    ASSERT_TRUE(f.PollAfterInterval());
    EXPECT_EQ(f.service->GetOwnedEntityCount(session), size_t{2});

    // Change scale on the same Transform the simulation has moved. Its authored position is unchanged.
    f.authored.GetComponent<Transform>(f.camera)->scale.y = 12.0f;
    f.Publish(f.Serialize());
    ASSERT_TRUE(f.PollAfterInterval());
    EXPECT_EQ(f.service->FindEntity(session, "Editor Camera"), camera);
    Spark::TemplateTransform actual{};
    ASSERT_TRUE(f.service->GetTransform(session, camera, actual));
    EXPECT_EQ(actual.scaleY, 12.0f);
    EXPECT_EQ(actual.posX, 45.0f);
    EXPECT_TRUE(f.service->HasMeshRenderer(session, prop));
    EXPECT_FALSE(f.PollAfterInterval());

    f.service->CloseSession(session);
    EXPECT_FALSE(Spark::IsPlaySceneActive(f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(f.world.GetRegistry().valid(unrelated));
}

TEST(Wave34Play_GameplayDestructionSurvivesEditsAndAuthoredRemoval)
{
    EditorPlayFixture f;
    const auto pickup = f.authored.CreateEntity("Pickup");
    f.authored.AddComponent<Transform>(pickup);
    f.Publish(f.Serialize());
    ASSERT_TRUE(Spark::ConfigurePlayScene(f.context, f.snapshot));
    const auto session = f.Load();
    ASSERT_NE(session, Spark::InvalidTemplateSceneSession);
    const auto livePickup = f.service->FindEntity(session, "Pickup");
    ASSERT_NE(livePickup, Spark::InvalidTemplateEntity);
    ASSERT_TRUE(f.service->DestroyOwnedEntity(session, livePickup));
    const auto replacement = f.world.CreateEntity("Host replacement");
    ASSERT_EQ(entt::to_entity(replacement), entt::to_entity(static_cast<EntityID>(livePickup)));
    ASSERT_NE(static_cast<uint32_t>(replacement), livePickup);
    f.world.AddComponent<Transform>(replacement).position.x = 79.0f;

    // Editing a collected pickup must neither resurrect it nor parent a new child
    // to its recycled slot. Independent edits still reach the live camera.
    f.authored.GetComponent<Transform>(pickup)->position.x = 91.0f;
    f.authored.GetComponent<Transform>(f.camera)->position.x = 17.0f;
    const auto child = f.authored.CreateEntity("New child");
    f.authored.AddComponent<Transform>(child);
    ASSERT_TRUE(f.authored.SetParent(child, pickup));
    f.Publish(f.Serialize());
    ASSERT_TRUE(f.PollAfterInterval());
    EXPECT_EQ(f.service->FindEntity(session, "Pickup"), Spark::InvalidTemplateEntity);
    EXPECT_EQ(f.service->GetOwnedEntityCount(session), size_t{2});
    const auto liveChild = f.service->FindEntity(session, "New child");
    ASSERT_TRUE(f.service->HasTransform(session, liveChild));
    EXPECT_TRUE(f.world.GetComponent<Transform>(static_cast<EntityID>(liveChild))->parent == entt::null);
    const auto camera = f.service->FindEntity(session, "Editor Camera");
    Spark::TemplateTransform pose{};
    ASSERT_TRUE(f.service->GetTransform(session, camera, pose));
    EXPECT_EQ(pose.posX, 17.0f);

    f.authored.DestroyEntity(pickup);
    ASSERT_TRUE(f.authored.SetParent(child, f.camera));
    f.Publish(f.Serialize());
    ASSERT_TRUE(f.PollAfterInterval());
    EXPECT_TRUE(f.world.GetComponent<Transform>(static_cast<EntityID>(liveChild))->parent ==
                static_cast<EntityID>(camera));
    f.service->CloseSession(session);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    ASSERT_TRUE(f.world.GetRegistry().valid(replacement));
    EXPECT_EQ(f.world.GetComponent<Transform>(replacement)->position.x, 79.0f);
    EXPECT_TRUE(f.world.GetComponent<Transform>(replacement)->children.empty());
}

TEST(Wave34Play_InvalidSnapshotsKeepLastGoodSceneAndRecoverInPlace)
{
    EditorPlayFixture f;
    f.Publish("{");
    ASSERT_TRUE(Spark::ConfigurePlayScene(f.context, f.snapshot));
    // The fixture also offers a valid eight-entity starter. A failed explicit load must not fall back to it.
    EXPECT_EQ(f.Load(), Spark::InvalidTemplateSceneSession);
    ASSERT_EQ(f.world.GetEntityCount(), size_t{0});
    f.Publish(f.Serialize());
    const auto session = f.Load();
    ASSERT_NE(session, Spark::InvalidTemplateSceneSession);
    const auto camera = f.service->FindEntity(session, "Editor Camera");
    ASSERT_TRUE(f.service->HasCamera(session, camera));

    f.authored.GetComponent<Transform>(f.camera)->position.x = 123.0f;
    const auto revised = f.Serialize();
    std::ofstream backup("Scenes/Current.sparkscene.bak", std::ios::binary);
    backup << revised;
    backup.close();
    ASSERT_TRUE(backup.good());
    f.Publish("{");
    EXPECT_FALSE(f.PollAfterInterval());
    Spark::TemplateTransform state{};
    ASSERT_TRUE(f.service->GetTransform(session, camera, state));
    EXPECT_EQ(state.posX, 3.0f);

    // Keep the edited camera valid. A permissive loader would accept the sibling missing its components array.
    auto incomplete = revised;
    const auto entities = incomplete.find(R"("entities")");
    ASSERT_NE(entities, std::string::npos);
    const auto begin = incomplete.find('[', entities);
    ASSERT_NE(begin, std::string::npos);
    incomplete.insert(begin + 1, R"({"id":1234,"name":"Incomplete","parent":-1},)");
    f.Publish(incomplete);
    EXPECT_FALSE(f.PollAfterInterval());
    EXPECT_EQ(f.service->GetOwnedEntityCount(session), size_t{1});
    ASSERT_TRUE(f.service->GetTransform(session, camera, state));
    EXPECT_EQ(state.posX, 3.0f);
    f.Publish(revised);
    ASSERT_TRUE(f.PollAfterInterval());
    ASSERT_TRUE(f.service->GetTransform(session, camera, state));
    EXPECT_EQ(state.posX, 123.0f);
    f.context.SetWorld(nullptr);
    EXPECT_FALSE(Spark::IsPlaySceneActive(f.context));
    EXPECT_FALSE(f.service->IsSessionActive(session));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_ContextOwnsLazyServiceAndSession)
{
    static_assert(std::is_trivial_v<Spark::TemplateTransform> && std::is_standard_layout_v<Spark::TemplateTransform>);
    PreviewFixture f;
    ASSERT_TRUE(f.service != nullptr);
    Spark::IEngineContext& sdk = f.context;
    EXPECT_TRUE(f.service == sdk.GetTemplateSceneService());
    const auto id = f.Load();
    ASSERT_NE(id, Spark::InvalidTemplateSceneSession);
    EXPECT_TRUE(f.service->IsSessionActive(id));
    EXPECT_EQ(f.service->GetOwnedEntityCount(id), size_t{8});
    EXPECT_EQ(f.world.GetEntityCount(), size_t{8});
    const auto camera = f.service->FindEntity(id, "Preview Camera");
    EXPECT_TRUE(f.service->HasTransform(id, camera));
    EXPECT_TRUE(f.service->HasCamera(id, camera));
    EXPECT_TRUE(f.service->HasLight(id, f.service->FindEntity(id, "Preview Light")));
    EXPECT_FALSE(f.service->HasMeshRenderer(id, camera));
    f.service->CloseSession(id);
    EXPECT_FALSE(f.service->IsSessionActive(id));
    EXPECT_EQ(f.service->GetOwnedEntityCount(id), size_t{0});
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_LoadRequiresWorldAndWritesOptInEvidence)
{
    PreviewFixture f;
    f.context.SetWorld(nullptr);
    const auto session = f.service->OpenSession("EmptyProject");
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(session, &PreviewPath, 1));
    EXPECT_FALSE(f.service->IsSessionActive(session));
    const fs::path marker = f.root / ".spark-template-live-smoke.log";
    EXPECT_FALSE(fs::exists(marker));
    f.context.SetWorld(&f.world);
    ASSERT_TRUE(f.service->LoadSceneFromCandidates(session, &PreviewPath, 1));
    const char* enabled = std::getenv("SPARK_TEMPLATE_LIVE_SMOKE_EVIDENCE");
    if (enabled && std::string_view(enabled) == "1")
    {
        std::ifstream input(marker);
        std::string line;
        ASSERT_TRUE(std::getline(input, line));
        EXPECT_STR_CONTAINS(line, "EmptyProject loaded scene '");
        EXPECT_STR_CONTAINS(line, "/Scenes/RuntimePreview.sparkscene' with 8 owned entities");
    }
    else
    {
        EXPECT_FALSE(fs::exists(marker));
    }
    f.service->CloseSession(session);
}

TEST(Wave3PublicSdk_WorldReplacementRetiresSessionsBeforeDetachment)
{
    World replacement;
    PreviewFixture f;
    const auto old = f.Load();
    ASSERT_TRUE(f.service->IsSessionActive(old));
    f.context.SetWorld(&f.world);
    EXPECT_TRUE(f.service->IsSessionActive(old));
    f.context.SetWorld(&replacement);
    EXPECT_FALSE(f.service->IsSessionActive(old));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(f.service == f.context.GetTemplateSceneService());
    const auto fresh = f.Load();
    EXPECT_NE(old, fresh);
    f.service->CloseSession(old);
    EXPECT_EQ(replacement.GetEntityCount(), size_t{8});
    f.context.RegisterSystem<World>(nullptr);
    EXPECT_EQ(replacement.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_TransformRoundTripDirtiesRealRenderer)
{
    PreviewFixture f;
    const auto id = f.Load();
    const auto entity = f.service->FindEntity(id, "Preview Ground");
    ASSERT_TRUE(f.service->HasMeshRenderer(id, entity));
    auto* mesh = f.world.GetComponent<MeshRenderer>(static_cast<EntityID>(entity));
    ASSERT_TRUE(mesh != nullptr);
    mesh->worldMatrixDirty = false;
    Spark::TemplateTransform t{};
    ASSERT_TRUE(f.service->GetTransform(id, entity, t));
    EXPECT_NEAR(t.posY, -0.15f, 0.001f);
    t = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    ASSERT_TRUE(f.service->SetTransform(id, entity, t));
    EXPECT_TRUE(mesh->worldMatrixDirty);
    Spark::TemplateTransform result{};
    ASSERT_TRUE(f.service->GetTransform(id, entity, result));
    EXPECT_EQ(result.posX, 1.0f);
    EXPECT_EQ(result.posY, 2.0f);
    EXPECT_EQ(result.posZ, 3.0f);
    EXPECT_EQ(result.rotX, 4.0f);
    EXPECT_EQ(result.rotY, 5.0f);
    EXPECT_EQ(result.rotZ, 6.0f);
    EXPECT_EQ(result.scaleX, 7.0f);
    EXPECT_EQ(result.scaleY, 8.0f);
    EXPECT_EQ(result.scaleZ, 9.0f);
    f.service->CloseSession(id);
}

TEST(Wave3PublicSdk_IndependentSessionsCannotMutateEachOtherOrHost)
{
    PreviewFixture f;
    const auto host = f.world.CreateEntity("Preview Camera");
    f.world.AddComponent<Transform>(host);
    const auto a = f.Load();
    const auto b = f.Load();
    ASSERT_NE(a, b);
    const auto first = f.service->FindEntity(a, "Preview Camera");
    const auto second = f.service->FindEntity(b, "Preview Camera");
    ASSERT_NE(first, second);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{17});
    EXPECT_FALSE(f.service->SetTransform(a, second, {}));
    EXPECT_FALSE(f.service->HasCamera(b, first));
    EXPECT_FALSE(f.service->HasTransform(b, static_cast<uint32_t>(host)));
    f.service->CloseSession(a);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{9});
    EXPECT_TRUE(f.service->HasCamera(b, second));
    f.service->CloseSession(b);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(f.world.GetRegistry().valid(host));
}

TEST(Wave3PublicSdk_InvalidAndRecycledHandlesAreRejected)
{
    PreviewFixture f;
    EXPECT_EQ(f.service->OpenSession(""), Spark::InvalidTemplateSceneSession);
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(0, &PreviewPath, 1));
    const auto id = f.Load();
    ASSERT_TRUE(f.service->IsSessionActive(id));
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(id, &PreviewPath, 1));
    EXPECT_EQ(f.service->FindEntity(id, "missing"), Spark::InvalidTemplateEntity);
    Spark::TemplateTransform t{};
    t.posX = 27;
    EXPECT_FALSE(f.service->GetTransform(id, Spark::InvalidTemplateEntity, t));
    EXPECT_EQ(t.posX, 27.0f);
    const auto raw = f.service->FindEntity(id, "Preview Origin");
    ASSERT_NE(raw, Spark::InvalidTemplateEntity);
    f.world.DestroyEntity(static_cast<EntityID>(raw));
    const auto host = f.world.CreateEntity("Host replacement");
    f.world.AddComponent<Transform>(host);
    EXPECT_FALSE(f.service->GetTransform(id, raw, t));
    EXPECT_FALSE(f.service->SetTransform(id, static_cast<uint32_t>(host), t));
    EXPECT_EQ(f.service->GetOwnedEntityCount(id), size_t{7});
    f.service->CloseSession(id);
    f.service->CloseSession(id);
    EXPECT_TRUE(f.world.GetRegistry().valid(host));
    EXPECT_EQ(f.service->CreateHudSprite(id, "HUD", "sheet.png", {}, {}), Spark::InvalidTemplateEntity);
}

TEST(Wave3PublicSdk_TraversalAndRootedCandidatesCannotLoadExistingScene)
{
    PreviewFixture f;
    const auto id = f.service->OpenSession("Traversal");
    const auto absolute = Spark::Automation::PathUtf8(f.root / PreviewPath);
    const char* paths[] = {nullptr, "", "Scenes/../Scenes/RuntimePreview.sparkscene", absolute.c_str()};
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(id, nullptr, 1));
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(id, paths, 0));
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(id, paths, 4));
    EXPECT_FALSE(f.service->IsSessionActive(id));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(f.service->LoadSceneFromCandidates(id, &PreviewPath, 1));
    f.service->CloseSession(id);
}

TEST(Wave3PublicSdk_MissingCameraRollsBackAndAllowsFallback)
{
    PreviewFixture f;
    std::ofstream("NoCamera.sparkscene")
        << R"({"version":1,"entities":[{"id":0,"name":"Prop","parent":-1,"components":[]}]})";
    const auto id = f.service->OpenSession("CameraProbe");
    const char* paths[] = {"NoCamera.sparkscene", PreviewPath};
    EXPECT_FALSE(f.service->LoadSceneFromCandidates(id, paths, 1));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(f.service->LoadSceneFromCandidates(id, paths, 2));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{8});
    f.service->CloseSession(id);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_EmptyProjectRejectsWrongNamedCameraAndTriesStartup)
{
    PreviewFixture f;
    std::ifstream input(PreviewPath);
    std::string text{std::istreambuf_iterator<char>(input), {}};
    input.close();
    const auto camera = text.find("Preview Camera");
    ASSERT_NE(camera, std::string::npos);
    text.replace(camera, std::string("Preview Camera").size(), "Other Camera");
    std::ofstream(PreviewPath) << text;
    EmptyProjectModule module;
    EXPECT_FALSE(module.OnLoad(&f.context));
    EXPECT_FALSE(module.HasEngineContext());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/EmptyProject" / PreviewPath, "Startup.sparkscene");
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{8});
    module.OnUnload();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_HudPlacementAndDirtyFlag)
{
    PreviewFixture f;
    const auto id = f.Load();
    const auto camera = f.service->FindEntity(id, "Preview Camera");
    ASSERT_TRUE(f.service->SetTransform(id, camera, {1, 2, 3, 0, 0, 0, 1, 1, 1}));
    const auto hud = f.service->CreateHudSprite(id, "HUD", "Assets/sheet.png", {0, 0, 0.5f, 1}, {1, 0, 0, 0.75f});
    ASSERT_NE(hud, Spark::InvalidTemplateEntity);
    const auto entity = static_cast<EntityID>(hud);
    auto* sprite = f.world.GetComponent<SpriteRenderer>(entity);
    ASSERT_TRUE(sprite != nullptr);
    EXPECT_EQ(sprite->texturePath, std::string("Assets/sheet.png"));
    EXPECT_EQ(sprite->sourceRect.z, 0.5f);
    EXPECT_EQ(sprite->color.w, 0.75f);
    auto& mesh = f.world.AddComponent<MeshRenderer>(entity);
    mesh.worldMatrixDirty = false;
    EXPECT_FALSE(f.service->PlaceHudSprite(id, hud, camera, 1, 2, 3, 4, 5));
    ASSERT_TRUE(f.service->PlaceHudSprite(id, camera, hud, 1, 2, 3, 4, 5));
    EXPECT_TRUE(mesh.worldMatrixDirty);
    Spark::TemplateTransform t{};
    ASSERT_TRUE(f.service->GetTransform(id, hud, t));
    EXPECT_EQ(t.posX, 2.0f);
    EXPECT_EQ(t.posY, 4.0f);
    EXPECT_EQ(t.posZ, 6.0f);
    EXPECT_EQ(t.scaleX, 4.0f);
    EXPECT_EQ(t.scaleY, 5.0f);
    EXPECT_EQ(f.service->GetOwnedEntityCount(id), size_t{9});
    f.service->CloseSession(id);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_InputTracksCurrentRegistry)
{
    PreviewFixture f;
    EXPECT_FALSE(f.service->IsKeyDown(-1));
    f.input.HandleMessage(WM_KEYDOWN, VK_F1, 0);
    EXPECT_TRUE(f.service->IsKeyDown(VK_F1));
    f.context.SetInput(nullptr);
    EXPECT_FALSE(f.service->IsKeyDown(VK_F1));
    f.context.SetInput(&f.input);
    f.input.HandleMessage(WM_KEYUP, VK_F1, 0);
    EXPECT_FALSE(f.service->IsKeyDown(VK_F1));
}

TEST(Wave3PublicSdk_EmptyProjectFullLifecycle)
{
    PreviewFixture f;
    EmptyProjectModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.HasEngineContext());
    EXPECT_FALSE(module.IsPreviewActive());
    EXPECT_FALSE(module.SupportsHotReload());
    module.OnUpdate(0.25f);
    EXPECT_EQ(module.GetEstimatedFps(), 4.0f);
    ASSERT_TRUE(module.OnLoad(&f.context));
    EXPECT_TRUE(module.IsPreviewActive());
    module.OnUpdate(0.125f);
    module.OnResize(1024, 768);
    module.OnRender();
    module.OnImGui();
    const auto summary = module.FormatHudSummary();
    EXPECT_STR_CONTAINS(summary, "EmptyProject");
    EXPECT_STR_CONTAINS(summary, "Frames: 1");
    EXPECT_STR_CONTAINS(summary, "FPS: 8");
    EXPECT_STR_CONTAINS(summary, "Cam: ");
    module.OnPause();
    f.input.HandleMessage(WM_KEYDOWN, VK_F1, 0);
    module.OnUpdate(0.2f);
    module.OnUpdate(0.2f);
    EXPECT_FALSE(module.IsControlsLegendVisible());
    EXPECT_EQ(module.GetUpdateCount(), uint64_t{1});
    f.input.HandleMessage(WM_KEYUP, VK_F1, 0);
    module.OnResume();
    module.OnUpdate(0.125f);
    EXPECT_EQ(module.GetElapsedSeconds(), 0.25f);
    module.OnUnload();
    EXPECT_FALSE(module.IsPreviewActive());
    EXPECT_FALSE(module.HasEngineContext());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave3PublicSdk_ProductionReplayProducerPreservesDeath)
{
    World world;
    const auto dead = world.CreateEntity();
    const auto empty = world.CreateEntity();
    const auto healthy = world.CreateEntity();
    const auto prop = world.CreateEntity();
    for (auto entity : {dead, empty, healthy, prop})
        world.AddComponent<Transform>(entity);
    world.AddComponent<HealthComponent>(dead).isDead = true;
    world.AddComponent<HealthComponent>(empty).health = 0;
    world.AddComponent<HealthComponent>(healthy).health = 42;
    Spark::ReplaySystem replay;
    replay.StartRecording();
    Spark::Core::Lifecycle::CaptureReplayFrame(world, replay, 0.1f);
    replay.StopRecording();
    const auto frame = replay.GetCurrentFrameCopy();
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->entities.size(), size_t{4});
    for (const auto& state : frame->entities)
    {
        const auto id = static_cast<EntityID>(state.entityId);
        EXPECT_EQ((state.flags & Spark::ReplayFlags::Alive) != 0, id == healthy || id == prop);
        if (id == healthy)
            EXPECT_EQ(state.health, 42.0f);
    }
}

TEST(Wave3PublicSdk_InstalledVerifierRequiresBuildProjectScratchAndConfig)
{
    using Spark::Automation::ValidateInstalledGameSdkOptions;
    PreviewFixture f;
    const fs::path repo(SPARK_TEST_SOURCE_DIR);
    const auto buildDir = f.root / "engine-build";
    const auto scratch = f.root / "results";
    fs::create_directory(buildDir);
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, scratch, "Release"));
    std::ofstream(buildDir / "CMakeCache.txt") << "CMAKE_GENERATOR:INTERNAL=Ninja\n";
    EXPECT_TRUE(ValidateInstalledGameSdkOptions(buildDir, repo, scratch, "Release"));
    EXPECT_TRUE(ValidateInstalledGameSdkOptions(buildDir, repo, scratch, "Debug"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, {}, scratch, "Debug"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, {}, "Debug"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, scratch, "Other"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, repo, "Release"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, repo / "scratch-inside-repo", "Release"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, buildDir, "Release"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, buildDir / "scratch-inside-build", "Release"));
    EXPECT_FALSE(ValidateInstalledGameSdkOptions(buildDir, repo, f.root, "Release"));
}

TEST(Wave3PublicSdk_UnicodePathsAndWindowsQuoting)
{
    using namespace Spark::Automation;
    const std::string utf8 = "project \xE6\xB8\xAC\xE8\xA9\xA6/\xF0\x9F\x8C\x8D.json";
    EXPECT_EQ(PathUtf8(PathFromUtf8(utf8)), utf8);
    EXPECT_TRUE(QuoteWindowsArgument(L"") == L"\"\"");
    EXPECT_TRUE(QuoteWindowsArgument(L"two words\\") == L"\"two words\\\\\"");
    EXPECT_TRUE(QuoteWindowsArgument(L"a\"b") == L"\"a\\\"b\"");
#ifdef _WIN32
    EXPECT_EQ(Utf8FromWide(WideFromUtf8(utf8)), utf8);
#endif
}

TEST(Wave3PublicSdk_BoundedLogMatchesAcrossChunks)
{
    Spark::Automation::StreamingLog log({"module ready", "absent"}, 8);
    log.Append("module ");
    log.Append("rea");
    log.Append("dy");
    for (int i = 0; i < 256; ++i)
        log.Append("0123456789");
    EXPECT_TRUE(log.Matches(0));
    EXPECT_FALSE(log.Matches(1));
    EXPECT_EQ(log.Tail(), std::string("23456789"));
    EXPECT_EQ(log.BytesRead(), uint64_t{2572});
    Spark::Automation::StreamingLog unicode({}, 3);
    unicode.Append("\xE6\xB8\xAC!");
    EXPECT_EQ(unicode.Tail(), std::string("!"));
}
