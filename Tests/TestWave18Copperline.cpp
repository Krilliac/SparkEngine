// Exercise the SDK metadata reader, the host OBJ loader and the demo's actual script-driven pickup state.
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptGraphMetrics.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoRuntime.h"
#include "VisualScriptGameplayHarness.h"
#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include <Spark/NativeDiagnostics.h>
#endif

#include <chrono>
#include <fstream>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace Copperline
{
    using Mesh = Spark::Graphics::Detail::OBJStaticMeshData;
    using Point = std::array<float, 3>;

    struct Decor
    {
        const char* entity;
        const char* model;
    };
    constexpr std::array<Decor, 8> Set{{
        {"VSKit_Motherboard", "motherboard"},
        {"VSKit_Gantries", "gantries"},
        {"VSKit_Casting", "casting"},
        {"VSKit_Contact_0", "contact"},
        {"VS_Player", "courier"},
        {"VS_Enemy_0", "sentry"},
        {"VS_HealthPack", "fieldkit"},
        {"VS_Coin_0", "token"},
    }};

    std::string Path(const Decor& item)
    {
        return std::string("Assets/Models/VisualScript/Copperline/") + item.model + ".obj";
    }

    Mesh Load(const Decor& item)
    {
        Mesh mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(
            std::filesystem::path(SPARK_TEST_SOURCE_DIR) / Path(item), mesh, error));
        ASSERT_TRUE(!mesh.indices.empty() && mesh.indices.size() % 3 == 0);
        ASSERT_TRUE(std::all_of(mesh.indices.begin(), mesh.indices.end(),
                                [&](uint32_t i) { return i < mesh.vertices.size(); }));
        return mesh;
    }

    Point Subtract(const Point& a, const Point& b)
    {
        return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    }
    Point Cross(const Point& a, const Point& b)
    {
        return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    }
    float Dot(const Point& a, const Point& b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    // Two-sided segment intersection. The three scenery assets are staged at identity.
    bool Blocked(const Mesh& mesh, const Point& from, const Point& to)
    {
        const auto direction = Subtract(to, from);
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]].position;
            const auto b = Subtract(mesh.vertices[mesh.indices[i + 1]].position, a);
            const auto c = Subtract(mesh.vertices[mesh.indices[i + 2]].position, a);
            const auto p = Cross(direction, c);
            const float determinant = Dot(b, p);
            if (std::abs(determinant) < 1.e-8f)
            {
                continue;
            }
            const auto offset = Subtract(from, a);
            const float u = Dot(offset, p) / determinant;
            if (u < 0 || u > 1)
            {
                continue;
            }
            const auto q = Cross(offset, b);
            const float v = Dot(direction, q) / determinant;
            const float t = Dot(c, q) / determinant;
            if (v >= 0 && u + v <= 1 && t > 0 && t < 1)
            {
                return true;
            }
        }
        return false;
    }
} // namespace Copperline

TEST(Wave18Copperline_RuntimeImportsCompleteContiguousMaterialBatches)
{
    size_t triangles = 0;
    for (const auto& item : Copperline::Set)
    {
        const auto mesh = Copperline::Load(item);
        std::set<int> materials;
        size_t next = 0;
        for (const auto& part : mesh.submeshes)
        {
            ASSERT_TRUE(part.materialId >= 0 && materials.insert(part.materialId).second);
            ASSERT_EQ(static_cast<size_t>(part.indexStart), next);
            ASSERT_TRUE(part.indexCount > 0 && part.indexCount % 3 == 0);
            ASSERT_TRUE(std::all_of(part.diffuseColor.begin(), part.diffuseColor.end(), [](float channel)
                                    { return std::isfinite(channel) && channel >= 0 && channel <= 1; }));
            next += part.indexCount;
        }
        EXPECT_EQ(next, mesh.indices.size());
        EXPECT_TRUE(materials.size() >= 3 && materials.size() <= 32);
        triangles += next / 3;
    }
    EXPECT_LE(triangles, size_t{36000});
}


TEST(Wave18Copperline_ScriptActorsClearTheStageAtBothBobExtremes)
{
    // Actor scale, rest height and scripted vertical amplitude in the authored unit system.
    using namespace Copperline;
    struct Motion
    {
        size_t asset;
        float scale, rest, bob;
    };
    constexpr std::array<Motion, 4> motions{
        {{4, 1, 1, 0}, {5, 1, 0, 0}, {6, 0.7f, 0.3f, 0.15f}, {7, 0.5f, 0.5f, 0.3f}}};
    const auto board = Load(Set[0]);
    for (int x = -17; x <= 41; x += 2)
    {
        for (int z = -10; z <= 22; z += 2)
        {
            const auto u = static_cast<float>(x) + 0.17f, v = static_cast<float>(z) + 0.33f;
            // The beveled plane under the board tops out at -0.04.
            ASSERT_TRUE(Blocked(board, {u, 0, v}, {u, -0.039f, v}));
        }
    }
    const auto ring = Load(Set[3]);
    for (const auto& motion : motions)
    {
        const auto model = Load(Set[motion.asset]);
        float low = 100, high = -100;
        for (const auto& vertex : model.vertices)
        {
            low = std::min(low, motion.scale * vertex.position[1] + motion.rest - motion.bob);
            high = std::max(high, motion.scale * vertex.position[1] + motion.rest + motion.bob);
        }
        EXPECT_GT(low, 0.04f);
        EXPECT_LT(high, 2.2f);
    }
    for (int i = 0; i < 5; ++i)
    {
        // Every marker is above its actual socket, with no board geometry occluding it.
        for (const auto& vertex : ring.vertices)
        {
            auto p = vertex.position;
            p[0] += static_cast<float>(5 * i - 10);
            p[2] += static_cast<float>(8 + 4 * (i % 2));
            ASSERT_TRUE(!Blocked(board, {p[0], 0.02f, p[2]}, p));
            ASSERT_TRUE(Blocked(board, p, {p[0], -0.039f, p[2]}));
        }
    }
}

namespace Copperline
{
    namespace fs = std::filesystem;
    using Spark::VisualScriptDemo::GraphMetrics;
    constexpr std::array<GraphMetrics, 5> Counts{
        {{88, 100, 7}, {89, 105, 8}, {140, 190, 13}, {56, 54, 6}, {112, 131, 9}}};
    const auto Assets = fs::path(SPARK_TEST_SOURCE_DIR) / "GameModules/SparkGameVisualScript/Assets";
} // namespace Copperline

TEST(Wave18Copperline_ShippedTopologyMatchesEverySourceGraph)
{
    using namespace Copperline;
    using namespace Spark::VisualScriptDemo;
    ASSERT_EQ(Counts.size(), ScriptManifest.size());
    for (size_t i = 0; i < Counts.size(); ++i)
    {
        const std::string name(ScriptManifest[i].className);
        const auto path = Assets / "Graphs" / (name + ".vscript");
        const auto counts = ReadGraphMetrics(path, name);
        ASSERT_TRUE(counts.has_value());
        EXPECT_EQ(counts->nodes, Counts[i].nodes);
        EXPECT_EQ(counts->connections, Counts[i].connections);
        EXPECT_EQ(counts->variables, Counts[i].variables);
        EXPECT_FALSE(ReadGraphMetrics(path, "WrongGraph").has_value());
    }
}

TEST(Wave18Copperline_GraphCountsIgnoreLabelsAndRejectBrokenEndpoints)
{
    using namespace Spark::VisualScriptDemo;
    const std::string good = R"({"format":"spark.vscript","version":1,"className":"Sample",
        "description":"fromNode","connections":[{"from":[7,0],"to":[21,0]}],
        "nodes":[{"id":7,"type":"OnStart","outputs":[{"kind":"Execution"}]},
        {"id":21,"type":"Print","inputs":[{"kind":"Execution"}]}],
        "variables":[{"name":"position","type":"String"}]})";
    const auto metrics = DecodeGraphMetrics(good, "Sample");
    ASSERT_TRUE(metrics.has_value());
    EXPECT_EQ(metrics->nodes, 2u);
    EXPECT_EQ(metrics->connections, 1u);
    EXPECT_EQ(metrics->variables, 1u);
    const auto reject = [&](const std::string& before, const std::string& after)
    {
        auto malformed = good;
        const auto at = malformed.find(before);
        ASSERT_TRUE(at != std::string::npos);
        malformed.replace(at, before.size(), after);
        EXPECT_FALSE(DecodeGraphMetrics(malformed, "Sample").has_value());
    };
    reject("[7,0]", "[7,1]");
    reject("[7,0]", "[7,-1]");
    reject("[7,0]", "[7,0.25]");
    reject("[21,0]", "[7,0]");
    reject("[21,0]", "[20,0]");
    reject("[21,0]", "[21,0,1]");
    reject("\"id\":21", "\"id\":7");
    reject("\"version\":1", "\"version\":1,\"version\":1");
    reject("\"variables\"", "\"fields\"");
    EXPECT_FALSE(DecodeGraphMetrics(good + "!", "Sample").has_value());
    EXPECT_FALSE(DecodeGraphMetrics(good.substr(0, good.size() - 1), "Sample").has_value());
    EXPECT_FALSE(DecodeGraphMetrics(good + std::string(GraphMetadataByteLimit, ' '), "Sample").has_value());
}

#ifdef SPARK_ANGELSCRIPT_SUPPORT
namespace Copperline
{
    using Diagnostics = Spark::NativeDiagnostics;
    struct LiveScene
    {
        struct GraphicsContext final : EngineContext
        {
            bool IsHeadless() const override { return false; }
        } context;
        VisualScriptGameplayHarness::GameplayFixture game;
        bool ready = false;

        LiveScene()
        {
            if (!game.ready)
            {
                return;
            }
            // Reuse the production input driver with a visible stage rather than its default null host.
            game.demo.reset();
            context.SetWorld(&game.world);
            context.SetInput(&game.input);
            game.demo.emplace(game.world, game.engine, &context);
            const std::array roots{VisualScriptGameplayHarness::SourceScriptRoot()};
            ready = game.demo->LoadScripts(roots) && game.demo->Spawn();
            if (ready)
            {
                game.scriptRuntime.Update(game.world, 0);
            }
        }

        void CheckLamp(int index, bool collected)
        {
            const auto coin = game.Find("VS_Coin_" + std::to_string(index));
            const auto lamp = game.Find("VSKit_Contact_" + std::to_string(index));
            ASSERT_TRUE(lamp != entt::null && coin != entt::null);
            ASSERT_TRUE(game.demo->Owns(coin) && game.demo->Owns(lamp));
            const auto* mesh = game.world.GetComponent<MeshRenderer>(lamp);
            ASSERT_TRUE(mesh != nullptr);
            EXPECT_EQ(game.Position(coin).x, game.Position(lamp).x);
            EXPECT_EQ(game.Position(coin).z, game.Position(lamp).z);
            EXPECT_EQ(game.Position(coin).y <= -50.0f, collected);
            EXPECT_EQ(mesh->baseColorTint.z, collected ? .83f : .13f);
            EXPECT_EQ(mesh->emissive, collected ? .8f : .38f);
        }
    };
} // namespace Copperline

TEST(Wave18Copperline_OptionalGraphFailureLeavesScriptsReadyAndReloadRefreshesTopology)
{
    using namespace Copperline;
    using namespace Spark::VisualScriptDemo;
    struct Stage
    {
        fs::path root;
        ~Stage()
        {
            if (!root.empty())
            {
                std::error_code ec;
                fs::remove_all(root, ec);
            }
        }
    } stage;
    const auto temp =
        fs::temp_directory_path() /
        ("spark-copperline-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(temp));
    stage.root = temp;
    const auto scripts = temp / "Scripts/Generated";
    ASSERT_TRUE(fs::create_directories(scripts));
    for (const auto& asset : ScriptManifest)
    {
        ASSERT_TRUE(fs::copy_file(Assets / "Scripts/Generated" / asset.fileName, scripts / asset.fileName));
    }
    const auto graphs = temp / "Graphs";
    ASSERT_TRUE(fs::create_directory(graphs));
    const auto file = graphs / "PlayerController.vscript";
    // A parseable graph with excessive trailing whitespace must fail the file-size guard.
    ASSERT_TRUE(fs::copy_file(Assets / "Graphs" / file.filename(), file));
    {
        std::ofstream stream(file, std::ios::app | std::ios::binary);
        stream << std::string(GraphMetadataByteLimit, ' ');
        ASSERT_TRUE(stream.good());
    }
    ASSERT_TRUE(fs::file_size(file) > GraphMetadataByteLimit);
    const std::array roots{scripts};
    VisualScriptGameplayHarness::GameplayFixture game(roots);
    ASSERT_TRUE(game.ready);
    ASSERT_EQ(game.demo->GetGraphSummaries().size(), Counts.size());
    for (const auto& graph : game.demo->GetGraphSummaries())
    {
        EXPECT_FALSE(graph.hasTopology);
        EXPECT_GT(graph.sourceLineCount, 0u);
    }
    const auto player = game.Find("VS_Player");
    ASSERT_TRUE(player != entt::null);
    ASSERT_TRUE(fs::copy_file(Assets / "Graphs" / file.filename(), file, fs::copy_options::overwrite_existing));
    ASSERT_TRUE(game.demo->ReloadScripts());
    ASSERT_EQ(game.demo->GetGraphSummaries().size(), Counts.size());
    const auto& first = game.demo->GetGraphSummaries().front();
    EXPECT_TRUE(first.hasTopology);
    EXPECT_EQ(first.connectionCount, Counts.front().connections);
    EXPECT_FALSE(game.demo->GetGraphSummaries()[1].hasTopology);
    EXPECT_TRUE(game.Find("VS_Player") == player);
    EXPECT_FALSE(game.AnyScriptFaulted());

    // An invalid edit must leave the live graph view and script bindings in place.
    {
        std::ofstream broken(scripts / "PlayerController.as", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(broken.good());
    }
    EXPECT_FALSE(game.demo->ReloadScripts());
    ASSERT_EQ(game.demo->GetGraphSummaries().size(), Counts.size());
    EXPECT_TRUE(game.demo->GetGraphSummaries().front().hasTopology);
    EXPECT_EQ(game.demo->GetGraphSummaries().front().connectionCount, Counts.front().connections);
    EXPECT_TRUE(game.Find("VS_Player") == player);

    // A fresh load invalidates the old manifest even when validation fails.
    game.demo->DestroyEntities();
    EXPECT_FALSE(game.demo->LoadScripts(roots));
    EXPECT_TRUE(game.demo->GetGraphSummaries().empty());
    EXPECT_TRUE(game.demo->GetScriptRoot().empty());
    EXPECT_TRUE(game.demo->GetReloadSummary().empty());
    EXPECT_STR_CONTAINS(game.demo->GetLastError(), "PlayerController.as");
}

TEST(Wave18Copperline_AuthoredActorBindingsAndClearOpeningSightlines)
{
    using namespace Copperline;
    LiveScene scene;
    ASSERT_TRUE(scene.ready);
    auto& game = scene.game;
    ASSERT_EQ(game.demo->GetEntities().size(), size_t{11});
    for (const auto& item : Set)
    {
        const auto id = game.Find(item.entity);
        ASSERT_TRUE(id != entt::null && game.demo->Owns(id));
        EXPECT_EQ(Diagnostics::WorldGetMeshPath(game.world, static_cast<uint32_t>(id)), Path(item));
    }
    const auto camera = game.Find("VS_MainCamera");
    ASSERT_TRUE(camera != entt::null && game.demo->Owns(camera));
    const auto* lens = game.world.GetComponent<Camera>(camera);
    const auto* transform = game.world.GetComponent<Transform>(camera);
    ASSERT_TRUE(lens && lens->isMainCamera && transform);
    constexpr float radians = 3.14159265f / 180.0f;
    EXPECT_EQ(transform->rotation.y, 0.0f);
    EXPECT_EQ(transform->rotation.z, 0.0f);
    const float angle = transform->rotation.x * radians;
    const float sine = std::sin(angle), cosine = std::cos(angle);
    const float f = std::tan(lens->fov * radians * 0.5f);
    const Point eye{transform->position.x, transform->position.y, transform->position.z};
    const std::array scenery{Load(Set[0]), Load(Set[1]), Load(Set[2])};
    constexpr std::array names{"VS_Player", "VS_Coin_0", "VS_Coin_1",     "VS_Coin_2",
                               "VS_Coin_3", "VS_Coin_4", "VS_HealthPack", "VS_Enemy_0"};
    for (const auto* name : names)
    {
        const auto id = game.Find(name);
        ASSERT_TRUE(id != entt::null);
        const auto pos = game.Position(id);
        const Point center{pos.x, pos.y + 0.38f, pos.z};
        const auto ray = Subtract(center, eye);
        const float z = ray[2] * cosine - ray[1] * sine;
        ASSERT_TRUE(z > lens->nearPlane && z < lens->farPlane);
        const float nx = ray[0] / (z * f * (16.0f / 9.0f)), ny = (ray[1] * cosine + ray[2] * sine) / (z * f);
        // Left strip is reserved for the initial inspector.
        EXPECT_TRUE(nx > -.30f && nx < .94f && std::abs(ny) < .92f);
        for (const auto& model : scenery)
        {
            EXPECT_FALSE(Blocked(model, eye, center));
        }
    }
}

TEST(Wave18Copperline_RealPickupRouteLightsEachSocketAndRestartResetsIt)
{
    using namespace Copperline;
    LiveScene scene;
    ASSERT_TRUE(scene.ready);
    auto& game = scene.game;
    const auto manager = game.Find("VS_GameManager");
    const auto camera = game.Find("VS_MainCamera");
    ASSERT_TRUE(manager != entt::null && camera != entt::null);
    for (int i = 0; i < 5; ++i)
    {
        scene.CheckLamp(i, false);
    }
    // Pickups must still drive the indicators after our camera yields to a host.
    auto& world = game.world;
    const auto host = world.CreateEntity("Host");
    world.AddComponent<Transform>(host, Transform{{11, 22, 33}, {}, {1, 1, 1}});
    world.AddComponent<Camera>(host, Camera{73, 0.1f, 5000, true});
    game.demo->EnsureStageCamera();
    ASSERT_TRUE(!world.GetRegistry().valid(camera));
    std::array<bool, 5> taken{};
    int steps = 0;
    for (int index : VisualScriptGameplayHarness::kCoinRoute)
    {
        const auto coin = game.Find("VS_Coin_" + std::to_string(index));
        ASSERT_TRUE(coin != entt::null);
        const auto p = game.Position(coin);
        while (game.Position(coin).y > -50.0f && steps < 3600)
        {
            game.SteerTowards(p.x, p.z);
            game.Tick();
            game.demo->EnsureStageCamera();
            ++steps;
        }
        ASSERT_TRUE(steps < 3600);
        taken[static_cast<size_t>(index)] = true;
        for (int i = 0; i < 5; ++i)
        {
            scene.CheckLamp(i, taken[static_cast<size_t>(i)]);
        }
    }
    game.ReleaseAllKeys();
    game.Tick();
    EXPECT_EQ(game.Health(manager), 500.0f);
    EXPECT_EQ(game.CountOutput("*** YOU WIN! ***"), size_t{1});
    EXPECT_FALSE(game.AnyScriptFaulted());
    ASSERT_TRUE(game.demo->Spawn());
    game.scriptRuntime.Update(world, 0);
    for (int i = 0; i < 5; ++i)
    {
        scene.CheckLamp(i, false);
    }
    game.demo->DestroyEntities();
    ASSERT_EQ(world.GetEntityCount(), size_t{1});
    ASSERT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(game.Position(host).x, 11.0f);
    EXPECT_EQ(game.Position(host).y, 22.0f);
    EXPECT_EQ(game.Position(host).z, 33.0f);
}

TEST(Wave18Copperline_OuterPatrolTrackingSkipsMissingMeshesAndDetachedWorld)
{
    using namespace Copperline;
    LiveScene scene;
    ASSERT_TRUE(scene.ready);
    auto& game = scene.game;
    const auto coin = game.Find("VS_Coin_0");
    const auto lamp = game.Find("VSKit_Contact_0");
    const auto camera = game.Find("VS_MainCamera");
    const auto player = game.Find("VS_Player");
    ASSERT_TRUE(coin != entt::null && lamp != entt::null && player != entt::null && camera != entt::null);
    auto* actor = game.world.GetComponent<Transform>(player);
    ASSERT_TRUE(actor != nullptr);
    actor->position = {20, 1, 8};
    game.demo->EnsureStageCamera();
    EXPECT_EQ(game.Position(camera).x, 4.0f);
    EXPECT_EQ(game.Position(camera).z, -13.0f);
    const auto count = game.demo->GetLiveKitPropCount();
    Diagnostics::WorldRemoveMesh(game.world, static_cast<uint32_t>(lamp));
    auto* pickup = game.world.GetComponent<Transform>(coin);
    ASSERT_TRUE(pickup != nullptr);
    pickup->position.y = -100;
    game.demo->EnsureStageCamera();
    EXPECT_EQ(game.demo->GetLiveKitPropCount() + size_t{1}, count);
    EXPECT_FALSE(Diagnostics::WorldHasMesh(game.world, static_cast<uint32_t>(lamp)));
    actor->position = {0, 1, 0};
    scene.context.SetWorld(nullptr);
    EXPECT_FALSE(game.demo->Owns(player));
    game.demo->EnsureStageCamera();
    EXPECT_EQ(game.Position(camera).x, 4.0f);
    scene.context.SetWorld(&game.world);
    game.demo->EnsureStageCamera();
    EXPECT_TRUE(game.demo->Owns(player));
    EXPECT_EQ(game.Position(camera).x, -6.0f);
}

TEST(Wave18Copperline_DemotedCameraRecoversAndYieldsToALateHost)
{
    using namespace Copperline;
    LiveScene scene;
    ASSERT_TRUE(scene.ready);
    auto& game = scene.game;
    auto& world = game.world;
    const auto original = game.Find("VS_MainCamera");
    ASSERT_TRUE(original != entt::null && game.demo->Owns(original));
    auto* camera = world.GetComponent<Camera>(original);
    ASSERT_TRUE(camera && camera->isMainCamera);
    const auto originalCount = world.GetEntityCount();
    camera->isMainCamera = false;
    game.demo->EnsureStageCamera();
    const auto recovered = game.Find("VS_MainCamera");
    ASSERT_TRUE(recovered != entt::null && recovered != original && game.demo->Owns(recovered));
    EXPECT_FALSE(world.GetRegistry().valid(original));
    const auto* replacement = world.GetComponent<Camera>(recovered);
    ASSERT_TRUE(replacement && replacement->isMainCamera);
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    EXPECT_EQ(world.GetEntityCount(), originalCount);
    game.demo->EnsureStageCamera();
    EXPECT_TRUE(game.Find("VS_MainCamera") == recovered);

    const auto host = world.CreateEntity("Host");
    world.AddComponent<Transform>(host, Transform{{11, 22, 33}, {}, {1, 1, 1}});
    world.AddComponent<Camera>(host, Camera{73, 0.1f, 5000, true});
    game.demo->EnsureStageCamera();
    EXPECT_FALSE(world.GetRegistry().valid(recovered));
    const auto* foreign = world.GetComponent<Camera>(host);
    ASSERT_TRUE(foreign && foreign->isMainCamera);
    EXPECT_EQ(game.Position(host).x, 11.0f);
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    world.DestroyEntity(host);
    game.demo->EnsureStageCamera();
    const auto finalCamera = game.Find("VS_MainCamera");
    ASSERT_TRUE(finalCamera != entt::null && game.demo->Owns(finalCamera));
    const auto* finalLens = world.GetComponent<Camera>(finalCamera);
    ASSERT_TRUE(finalLens && finalLens->isMainCamera);
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    EXPECT_EQ(world.GetEntityCount(), originalCount);
    game.demo->DestroyEntities();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave18Copperline_RestartDuringWorldHandoffPreservesTheOriginalScene)
{
    using namespace Copperline;
    World replacement;
    const auto foreign = replacement.CreateEntity("VS_Player");
    LiveScene scene;
    ASSERT_TRUE(scene.ready);
    auto& game = scene.game;
    const auto actors = game.demo->GetEntities();
    const auto props = game.demo->GetKitProps();
    const auto count = game.world.GetEntityCount();
    const auto owner = game.Find("VS_Player");
    ASSERT_TRUE(owner != entt::null && game.demo->Owns(owner));
    ASSERT_EQ(actors.size(), size_t{11});
    ASSERT_TRUE(!props.empty());

    scene.context.SetWorld(nullptr);
    EXPECT_FALSE(game.demo->Spawn());
    EXPECT_STR_CONTAINS(game.demo->GetLastError(), "detached");
    EXPECT_EQ(game.world.GetEntityCount(), count);
    scene.context.SetWorld(&replacement);
    EXPECT_FALSE(game.demo->Spawn());
    EXPECT_STR_CONTAINS(game.demo->GetLastError(), "detached");
    EXPECT_FALSE(game.demo->Owns(owner));
    EXPECT_TRUE(replacement.GetRegistry().valid(foreign));
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_EQ(game.world.GetEntityCount(), count);
    EXPECT_TRUE(game.demo->GetEntities() == actors);
    EXPECT_TRUE(game.demo->GetKitProps() == props);

    scene.context.SetWorld(&game.world);
    for (const auto actor : actors)
    {
        ASSERT_TRUE(game.demo->Owns(actor));
    }
    for (const auto prop : props)
    {
        ASSERT_TRUE(game.demo->Owns(prop));
    }
    const auto z = game.Position(owner).z;
    game.SteerTowards(0, 8);
    for (int frame = 0; frame < 8; ++frame)
    {
        game.Tick();
    }
    game.ReleaseAllKeys();
    EXPECT_GT(game.Position(owner).z, z);
    EXPECT_FALSE(game.AnyScriptFaulted());
    ASSERT_TRUE(game.demo->Spawn());
    EXPECT_TRUE(game.demo->GetLastError().empty());
    EXPECT_FALSE(game.world.GetRegistry().valid(owner));
    EXPECT_EQ(game.world.GetEntityCount(), count);
}
#endif
