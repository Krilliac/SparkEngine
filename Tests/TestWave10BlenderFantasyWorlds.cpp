/** @file TestWave10BlenderFantasyWorlds.cpp
 * Production export contracts and live fantasy showcase ownership regressions.
 * The coordinator registers this translation unit in SparkTests after shard integration.
 */
#include "TestFramework.h"
#include <Spark/JsonUtils.h>
#include <Spark/Version.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"
#include "../GameModules/SparkGameARPG/Source/Core/SparkGameARPG.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGDungeonSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWFrontierScene.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

namespace
{
    namespace fs = std::filesystem;
    using Json = Spark::Json::Value;

    fs::path FantasyRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    std::string FantasyRead(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.is_open());
        std::ostringstream text;
        text << input.rdbuf();
        return text.str();
    }

    Json FantasyManifest(std::string_view module)
    {
        Json document;
        const auto text = FantasyRead(FantasyRoot() / "Art/Blender" / module / "provenance.json");
        ASSERT_TRUE(Spark::Json::ParseStrict(text, &document));
        EXPECT_EQ(document["blender_version"].AsString(), std::string("5.2.1 LTS"));
        ASSERT_TRUE(document["assets"].Size() > size_t{0});
        return document;
    }

    fs::path FantasyExportPath(const Json& record, const char* key)
    {
        const std::string text = record[key].AsString();
        ASSERT_FALSE(text.empty());
        const auto path = fs::path(text);
        ASSERT_FALSE(path.is_absolute());
        ASSERT_TRUE(text.find('\\') == std::string::npos);
        for (const auto& part : path)
        {
            ASSERT_TRUE(part != "..");
        }
        const auto absolute = FantasyRoot() / path;
        ASSERT_TRUE(fs::is_regular_file(absolute));
        return absolute;
    }

    struct FantasyObj
    {
        std::vector<std::array<double, 3>> vertices;
        size_t uvCount = 0;
        size_t normalCount = 0;
        size_t triangles = 0;
        std::array<double, 3> minimum{INFINITY, INFINITY, INFINITY};
        std::array<double, 3> maximum{-INFINITY, -INFINITY, -INFINITY};
    };

    FantasyObj FantasyReadObj(const fs::path& path)
    {
        FantasyObj mesh;
        std::ifstream input(path);
        ASSERT_TRUE(input.is_open());
        std::set<std::string> usedMaterials;
        std::vector<std::string> libraries;
        std::string line;
        while (std::getline(input, line))
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "v" || kind == "vn" || kind == "vt")
            {
                std::array<double, 3> value{};
                const size_t count = kind == "vt" ? 2 : 3;
                for (size_t axis = 0; axis < count; ++axis)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> value[axis]));
                    EXPECT_TRUE(std::isfinite(value[axis]));
                }
                if (kind == "v")
                {
                    mesh.vertices.push_back(value);
                    for (size_t axis = 0; axis < 3; ++axis)
                    {
                        mesh.minimum[axis] = (std::min)(mesh.minimum[axis], value[axis]);
                        mesh.maximum[axis] = (std::max)(mesh.maximum[axis], value[axis]);
                    }
                }
                else if (kind == "vt")
                {
                    ++mesh.uvCount;
                }
                else
                {
                    ++mesh.normalCount;
                    EXPECT_GT(value[0] * value[0] + value[1] * value[1] + value[2] * value[2], 1.0e-12);
                }
            }
            else if (kind == "f")
            {
                std::array<size_t, 3> indices{};
                for (size_t corner = 0; corner < 3; ++corner)
                {
                    std::string token;
                    ASSERT_TRUE(static_cast<bool>(row >> token));
                    EXPECT_EQ(std::count(token.begin(), token.end(), '/'), 2);
                    std::replace(token.begin(), token.end(), '/', ' ');
                    std::istringstream stream(token);
                    size_t vertex = 0, uv = 0, normal = 0;
                    ASSERT_TRUE(static_cast<bool>(stream >> vertex >> uv >> normal));
                    ASSERT_TRUE(vertex > 0 && vertex <= mesh.vertices.size());
                    ASSERT_TRUE(uv > 0 && uv <= mesh.uvCount);
                    ASSERT_TRUE(normal > 0 && normal <= mesh.normalCount);
                    indices[corner] = vertex - 1;
                }
                std::string excess;
                EXPECT_FALSE(static_cast<bool>(row >> excess));
                const auto& a = mesh.vertices[indices[0]];
                const auto& b = mesh.vertices[indices[1]];
                const auto& c = mesh.vertices[indices[2]];
                const std::array<double, 3> ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const std::array<double, 3> ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const double x = ab[1] * ac[2] - ab[2] * ac[1];
                const double y = ab[2] * ac[0] - ab[0] * ac[2];
                const double z = ab[0] * ac[1] - ab[1] * ac[0];
                EXPECT_GT(x * x + y * y + z * z, 1.0e-20);
                ++mesh.triangles;
            }
            else if (kind == "mtllib")
            {
                std::string name;
                row >> name;
                libraries.push_back(name);
            }
            else if (kind == "usemtl")
            {
                std::string name;
                row >> name;
                usedMaterials.insert(name);
            }
        }
        EXPECT_GT(mesh.vertices.size(), size_t{0});
        EXPECT_GT(mesh.uvCount, size_t{0});
        EXPECT_GT(mesh.normalCount, size_t{0});
        EXPECT_GT(mesh.triangles, size_t{0});
        ASSERT_EQ(libraries.size(), size_t{1});
        EXPECT_EQ(libraries.front(), path.stem().string() + ".mtl");
        const auto material = FantasyRead(path.parent_path() / libraries.front());
        ASSERT_FALSE(usedMaterials.empty());
        for (const auto& name : usedMaterials)
        {
            EXPECT_TRUE(material.find("newmtl " + name + "\n") != std::string::npos ||
                        material.find("newmtl " + name + "\r\n") != std::string::npos);
        }
        return mesh;
    }

    void FantasyExpectBounds(const FantasyObj& mesh, const Json& bounds)
    {
        ASSERT_EQ(bounds["min"].Size(), size_t{3});
        ASSERT_EQ(bounds["max"].Size(), size_t{3});
        for (size_t axis = 0; axis < 3; ++axis)
        {
            const double low = bounds["min"][axis].AsNumber();
            const double high = bounds["max"][axis].AsNumber();
            EXPECT_TRUE(std::isfinite(low) && std::isfinite(high));
            EXPECT_LE(low, high);
            EXPECT_NEAR(mesh.minimum[axis], low, 1.0e-5);
            EXPECT_NEAR(mesh.maximum[axis], high, 1.0e-5);
        }
    }

    void FantasyCheckSources(std::string_view module, std::initializer_list<const char*> required)
    {
        const auto manifest = FantasyManifest(module);
        EXPECT_EQ(manifest["module"].AsString(), std::string(module));
        EXPECT_EQ(manifest["library"]["path"].AsString(), std::string("tools/blender/spark_kit.py"));
        const auto blend = FantasyExportPath(manifest["blend"], "path");
        EXPECT_GT(fs::file_size(blend), std::uintmax_t{0});
        std::set<std::string> names;
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& asset = manifest["assets"][i];
            const auto path = FantasyExportPath(asset, "obj_path");
            EXPECT_EQ(path.stem().string(), asset["name"].AsString());
            EXPECT_TRUE(names.insert(path.stem().string()).second);
            EXPECT_EQ(FantasyExportPath(asset, "mtl_path"), path.parent_path() / (path.stem().string() + ".mtl"));
            const auto mesh = FantasyReadObj(path);
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(asset["triangle_count"].AsInt()));
            EXPECT_LE(mesh.triangles, static_cast<size_t>(asset["triangle_budget"].AsInt()));
            FantasyExpectBounds(mesh, asset["bounds"]);
            EXPECT_NEAR(mesh.minimum[1], 0.0, 1.0e-5);
        }
        for (const char* name : required)
        {
            EXPECT_TRUE(names.contains(name));
        }
    }

    void FantasyCheckLods(std::string_view module)
    {
        const auto manifest = FantasyManifest(module);
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& source = manifest["assets"][i];
            const auto& lod = source["variants"]["lod1"];
            const auto path = FantasyExportPath(lod, "obj_path");
            EXPECT_EQ(path.stem().string(), source["name"].AsString() + "_lod1");
            EXPECT_EQ(FantasyExportPath(lod, "mtl_path"), path.parent_path() / (path.stem().string() + ".mtl"));
            const auto mesh = FantasyReadObj(path);
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(lod["triangle_count"].AsInt()));
            EXPECT_LT(mesh.triangles, static_cast<size_t>(source["triangle_count"].AsInt()));
            EXPECT_LE(mesh.triangles * 5, static_cast<size_t>(source["triangle_count"].AsInt()) * 2);
            EXPECT_NEAR(mesh.minimum[1], 0.0, 0.04);
            FantasyExpectBounds(mesh, lod["bounds"]);
        }
    }

    void FantasyCheckCollisions(std::string_view module)
    {
        const auto manifest = FantasyManifest(module);
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& collision = manifest["assets"][i]["variants"]["collision"];
            const auto path = FantasyExportPath(collision, "obj_path");
            EXPECT_EQ(path.stem().string(), manifest["assets"][i]["name"].AsString() + "_collision");
            EXPECT_EQ(FantasyExportPath(collision, "mtl_path"), path.parent_path() / (path.stem().string() + ".mtl"));
            const auto mesh = FantasyReadObj(path);
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(collision["triangle_count"].AsInt()));
            EXPECT_LE(mesh.triangles, static_cast<size_t>(collision["triangle_cap"].AsInt()));
            EXPECT_LE(mesh.triangles, size_t{200});
            FantasyExpectBounds(mesh, collision["bounds"]);
        }
    }

    void FantasyCheckSdkBoundary(std::string_view module)
    {
        const auto source = FantasyRoot() / "GameModules" / module / "Source";
        size_t files = 0;
        for (const auto& entry : fs::recursive_directory_iterator(source))
        {
            const auto ext = entry.path().extension().string();
            if (!entry.is_regular_file() || (ext != ".h" && ext != ".cpp" && ext != ".inl"))
            {
                continue;
            }
            ++files;
            std::istringstream text(FantasyRead(entry.path()));
            std::string line;
            while (std::getline(text, line))
            {
                const auto begin = line.find_first_not_of(" \t");
                if (begin == std::string::npos || line[begin] != '#')
                {
                    continue;
                }
                const auto include = line.find("include", begin + 1);
                if (include == std::string::npos)
                {
                    continue;
                }
                std::replace(line.begin(), line.end(), '\\', '/');
                EXPECT_TRUE(line.find("SparkEngine/Source") == std::string::npos);
                EXPECT_TRUE(line.find("ThirdParty/") == std::string::npos);
            }
        }
        EXPECT_GT(files, size_t{0});
        const auto cmake = FantasyRead(FantasyRoot() / "GameModules" / module / "CMakeLists.txt");
        EXPECT_TRUE(cmake.find("COMPONENTS GameModules") != std::string::npos);
        EXPECT_TRUE(cmake.find("SparkSDK/Include") != std::string::npos);
        EXPECT_TRUE(cmake.find("INCLUDE_DIRECTORIES") != std::string::npos);
        EXPECT_TRUE(cmake.find("FATAL_ERROR") != std::string::npos);
        EXPECT_TRUE(cmake.find("SparkEngineLib") == std::string::npos);
        EXPECT_TRUE(cmake.find("spark_add_game_module(" + std::string(module)) != std::string::npos);
        EXPECT_EQ(SPARK_SDK_VERSION, 17u);
    }

#ifdef SPARK_TEST_HAS_IMGUI
    class FantasyContext final : public EngineContext
    {
      public:
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    EntityID FantasyFind(World& world, std::string_view name)
    {
        for (const auto entity : world.GetEntitiesWith<NameComponent>())
        {
            const auto* label = world.GetComponent<NameComponent>(entity);
            if (label && label->name == name)
            {
                return entity;
            }
        }
        return entt::null;
    }

    Transform FantasyPose(World& world, std::string_view name)
    {
        const auto id = FantasyFind(world, name);
        ASSERT_TRUE(id != entt::null);
        const auto* transform = world.GetComponent<Transform>(id);
        ASSERT_TRUE(transform != nullptr);
        return *transform;
    }

    void FantasyFiniteScene(World& world)
    {
        size_t meshes = 0;
        for (const auto id : world.GetEntitiesWith<MeshRenderer>())
        {
            const auto* mesh = world.GetComponent<MeshRenderer>(id);
            ASSERT_TRUE(mesh != nullptr);
            EXPECT_TRUE(std::isfinite(mesh->baseColorTint.x) && std::isfinite(mesh->baseColorTint.y) &&
                        std::isfinite(mesh->baseColorTint.z) && std::isfinite(mesh->baseColorTint.w));
            EXPECT_TRUE(std::isfinite(mesh->emissive));
            ++meshes;
        }
        EXPECT_GT(meshes, size_t{0});
        for (const auto id : world.GetEntitiesWith<Transform>())
        {
            const auto* pose = world.GetComponent<Transform>(id);
            ASSERT_TRUE(pose != nullptr);
            EXPECT_TRUE(std::isfinite(pose->position.x) && std::isfinite(pose->position.y) &&
                        std::isfinite(pose->position.z));
            EXPECT_TRUE(std::isfinite(pose->rotation.x) && std::isfinite(pose->rotation.y) &&
                        std::isfinite(pose->rotation.z));
            EXPECT_TRUE(std::isfinite(pose->scale.x) && std::isfinite(pose->scale.y) && std::isfinite(pose->scale.z));
        }
        for (const auto id : world.GetEntitiesWith<Camera>())
        {
            const auto* camera = world.GetComponent<Camera>(id);
            ASSERT_TRUE(camera != nullptr);
            EXPECT_TRUE(std::isfinite(camera->fov) && std::isfinite(camera->nearPlane) &&
                        std::isfinite(camera->farPlane));
            EXPECT_GT(camera->nearPlane, 0.0f);
            EXPECT_GT(camera->farPlane, camera->nearPlane);
        }
    }

    void FantasyRequireLandmark(World& world, std::string_view name, std::string_view expectedMesh = {})
    {
        const auto id = FantasyFind(world, name);
        ASSERT_TRUE(id != entt::null);
        const auto* mesh = world.GetComponent<MeshRenderer>(id);
        ASSERT_TRUE(mesh && mesh->visible);
        EXPECT_TRUE(fs::is_regular_file(FantasyRoot() / mesh->meshPath));
        if (!expectedMesh.empty())
        {
            EXPECT_EQ(mesh->meshPath, std::string(expectedMesh));
        }
    }

    EntityID FantasyHostCamera(World& world)
    {
        const auto id = world.CreateEntity("Fantasy_HostCamera");
        world.AddComponent<Camera>(id).isMainCamera = true;
        auto& pose = world.AddComponent<Transform>(id);
        pose.position = {9, 13, -17};
        pose.rotation = {21, 5, 0};
        return id;
    }

    void FantasyExpectHostCamera(World& world, EntityID id)
    {
        ASSERT_TRUE(world.GetRegistry().valid(id));
        const auto* camera = world.GetComponent<Camera>(id);
        const auto* pose = world.GetComponent<Transform>(id);
        ASSERT_TRUE(camera && camera->isMainCamera && pose);
        EXPECT_NEAR(pose->position.x, 9, 1.0e-5f);
        EXPECT_NEAR(pose->position.y, 13, 1.0e-5f);
        EXPECT_NEAR(pose->position.z, -17, 1.0e-5f);
        EXPECT_NEAR(pose->rotation.x, 21, 1.0e-5f);
        EXPECT_NEAR(pose->rotation.y, 5, 1.0e-5f);
    }

    constexpr std::array<float, 5> kFantasyInvalidDelta{0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
                                                        std::numeric_limits<float>::infinity(),
                                                        -std::numeric_limits<float>::infinity()};

    struct FantasyRpg
    {
        World world;
        FantasyContext context;
        RPG::RPGWorldSetup scene;
        FantasyRpg() { context.SetWorld(&world); }
        ~FantasyRpg() { scene.Shutdown(); }
        void Start()
        {
            ASSERT_TRUE(scene.Initialize(&context));
            scene.SyncShowcaseScene(1, false);
        }
    };

    struct FantasyMmo
    {
        World world;
        FantasyContext context;
        MMO::MMOWorldSetup scene;
        FantasyMmo() { context.SetWorld(&world); }
        ~FantasyMmo() { scene.Shutdown(); }
        void Start()
        {
            ASSERT_TRUE(scene.Initialize(&context));
            scene.SyncShowcaseHub(1, false);
        }
    };

    struct FantasyFrontier
    {
        World world;
        FantasyContext context;
        OpenWorld::OWPlayerSystem player;
        OpenWorld::OWFrontierScene scene;
        FantasyFrontier() { context.SetWorld(&world); }
        ~FantasyFrontier()
        {
            scene.Close();
            player.Shutdown();
        }
        void Start()
        {
            ASSERT_TRUE(player.Initialize(&context));
            scene.Open(context.GetTemplateSceneService(), player, context.headless, &context);
        }
    };
#endif
} // namespace

TEST(Wave10BlenderFantasy_RpgSourceMeshesAndFreshManifest)
{
    FantasyCheckSources("SparkGameRPG", {"village_well", "quest_signpost", "treasure_chest", "wall_sconce", "barrel",
                                         "dungeon_arch", "hearth_brazier", "oath_altar", "village_cottage"});
}

TEST(Wave10BlenderFantasy_ArpgSourceMeshesAndFreshManifest)
{
    FantasyCheckSources("SparkGameARPG",
                        {"spike_trap", "destructible_urn", "loot_pile", "portal_gate", "crypt_pillar", "rune_shrine",
                         "boss_dais", "reliquary_chest", "crypt_brazier", "hero_proxy", "enemy_proxy"});
}

TEST(Wave10BlenderFantasy_OpenWorldSourceMeshesAndFreshManifest)
{
    FantasyCheckSources("SparkGameOpenWorld", {"watchtower", "bridge_segment", "ruined_arch", "sun_needle",
                                               "pathfinder_tent", "campfire", "high_pass"});
}

TEST(Wave10BlenderFantasy_MmoKitSourceMeshesAndFreshManifest)
{
    FantasyCheckSources("SparkGameMMO", {"quest_board", "vendor_stall", "portal_ring", "guild_waystone", "plaza_lamp"});
}

TEST(Wave10BlenderFantasy_RpgLodStreamsAndReduction)
{
    FantasyCheckLods("SparkGameRPG");
}
TEST(Wave10BlenderFantasy_ArpgLodStreamsAndReduction)
{
    FantasyCheckLods("SparkGameARPG");
}
TEST(Wave10BlenderFantasy_OpenWorldLodStreamsAndReduction)
{
    FantasyCheckLods("SparkGameOpenWorld");
}
TEST(Wave10BlenderFantasy_MmoKitLodStreamsAndReduction)
{
    FantasyCheckLods("SparkGameMMO");
}
TEST(Wave10BlenderFantasy_RpgCollisionCapsAndBounds)
{
    FantasyCheckCollisions("SparkGameRPG");
}
TEST(Wave10BlenderFantasy_ArpgCollisionCapsAndBounds)
{
    FantasyCheckCollisions("SparkGameARPG");
}
TEST(Wave10BlenderFantasy_OpenWorldCollisionCapsAndBounds)
{
    FantasyCheckCollisions("SparkGameOpenWorld");
}
TEST(Wave10BlenderFantasy_MmoKitCollisionCapsAndBounds)
{
    FantasyCheckCollisions("SparkGameMMO");
}

TEST(Wave10BlenderFantasy_MmoSculptedPropsStreamsBudgetAndOriginalBounds)
{
    const auto manifest = FantasyManifest("MMO");
    ASSERT_EQ(manifest["assets"].Size(), size_t{16});
    FantasyExportPath(manifest["blend"], "path");
    std::set<std::string> names;
    for (size_t i = 0; i < manifest["assets"].Size(); ++i)
    {
        const auto& asset = manifest["assets"][i];
        EXPECT_TRUE(names.insert(asset["name"].AsString()).second);
        FantasyExportPath(asset, "mtl_path");
        const auto mesh = FantasyReadObj(FantasyExportPath(asset, "obj_path"));
        EXPECT_EQ(mesh.triangles, static_cast<size_t>(asset["triangle_count"].AsInt()));
        EXPECT_LE(mesh.triangles, size_t{5000});
        FantasyExpectBounds(mesh, asset["original_bounds"]);
    }
}

TEST(Wave10BlenderFantasy_RpgPublicSdkHeaderBoundary)
{
    FantasyCheckSdkBoundary("SparkGameRPG");
}
TEST(Wave10BlenderFantasy_ArpgPublicSdkHeaderBoundary)
{
    FantasyCheckSdkBoundary("SparkGameARPG");
}
TEST(Wave10BlenderFantasy_OpenWorldPublicSdkHeaderBoundary)
{
    FantasyCheckSdkBoundary("SparkGameOpenWorld");
}
TEST(Wave10BlenderFantasy_MmoPublicSdkHeaderBoundary)
{
    FantasyCheckSdkBoundary("SparkGameMMO");
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave10BlenderFantasy_RpgLayeredVillageAndDungeonLandmarks)
{
    FantasyRpg run;
    run.Start();
    FantasyRequireLandmark(run.world, "RPG_VillageWell", "Assets/Models/RPG/Kit/village_well.obj");
    FantasyRequireLandmark(run.world, "RPG_DungeonArch");
    FantasyRequireLandmark(run.world, "RPG_HearthWest");
    FantasyRequireLandmark(run.world, "RPG_OathAltar");
    const auto well = FantasyPose(run.world, "RPG_VillageWell");
    const auto arch = FantasyPose(run.world, "RPG_DungeonArch");
    EXPECT_GT(arch.position.z, well.position.z);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_RpgHeadlessHasNoDecorativeEntities)
{
    FantasyRpg run;
    run.context.headless = true;
    run.Start();
    EXPECT_FALSE(run.scene.HasShowcaseScene());
    EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_RpgHostMainCameraSurvivesReload)
{
    FantasyRpg run;
    const auto host = FantasyHostCamera(run.world);
    run.Start();
    run.scene.Update(0.1f);
    run.scene.SyncShowcaseScene(3, true);
    FantasyExpectHostCamera(run.world, host);
    run.scene.Shutdown();
    EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    FantasyExpectHostCamera(run.world, host);
}

TEST(Wave10BlenderFantasy_RpgInvalidDeltaAndLargeDeltaStayFinite)
{
    FantasyRpg run;
    run.Start();
    const auto count = run.world.GetEntityCount();
    const auto before = FantasyPose(run.world, "RPG_Hero_Body");
    for (float dt : kFantasyInvalidDelta)
    {
        run.scene.Update(dt);
        run.scene.SyncShowcaseScene(1, false);
        const auto after = FantasyPose(run.world, "RPG_Hero_Body");
        EXPECT_NEAR(after.position.y, before.position.y, 1.0e-6f);
    }
    run.scene.Update(5.0f);
    run.scene.SyncShowcaseScene(1, false);
    EXPECT_EQ(run.world.GetEntityCount(), count);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_RpgDeltaClampsAtQuarterSecond)
{
    FantasyRpg large;
    FantasyRpg bounded;
    large.Start();
    bounded.Start();
    large.scene.Update(5.0f);
    bounded.scene.Update(0.25f);
    large.scene.SyncShowcaseScene(1, false);
    bounded.scene.SyncShowcaseScene(1, false);
    EXPECT_NEAR(FantasyPose(large.world, "RPG_Hero_Body").position.y,
                FantasyPose(bounded.world, "RPG_Hero_Body").position.y, 1.0e-6f);
}

TEST(Wave10BlenderFantasy_RpgWorldSwapRetiresOldOwnedEntities)
{
    World replacement;
    const auto sentinel = replacement.CreateEntity("ForeignReplacement");
    FantasyRpg run;
    const auto original = run.world.CreateEntity("ForeignOriginal");
    run.Start();
    run.context.SetWorld(&replacement);
    run.scene.SyncShowcaseScene(3, true);
    EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(run.world.GetRegistry().valid(original));
    FantasyFiniteScene(replacement);
    run.scene.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_TRUE(replacement.GetRegistry().valid(sentinel));
}

TEST(Wave10BlenderFantasy_ArpgSanctuaryHasPillarsShrineAndDais)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    FantasyRequireLandmark(world, "Crypt_Pillar_West", "Assets/Models/ModuleKits/ARPG/necrotic_combat_pillar.obj");
    FantasyRequireLandmark(world, "Crypt_ChoirWest", "Assets/Models/ARPG/Kit/crypt_pillar.obj");
    FantasyRequireLandmark(world, "Crypt_RuneShrine");
    FantasyRequireLandmark(world, "Crypt_Dais");
    FantasyFiniteScene(world);
    module.OnUnload();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_ArpgHeadlessSkipsSanctuaryDressing)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    context.headless = true;
    ARPG::ARPGDungeonSystem dungeon;
    ASSERT_TRUE(dungeon.Initialize(&context));
    EXPECT_TRUE(dungeon.GetCryptKitEntities().empty());
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
    dungeon.RebuildCryptKitAfterWorldLoad();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
    dungeon.Shutdown();

    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    module.OnUpdate(0.016f);
    EXPECT_FALSE(module.GetMainCameraEntity().has_value());
    EXPECT_FALSE(module.GetCryptFloorEntity().has_value());
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
    module.OnUnload();
}

TEST(Wave10BlenderFantasy_ArpgRebuildAndInvalidDeltaPreserveForeignEntities)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    // A live rebuild must not mistake a host entity sharing the kit prefix for a loaded copy.
    const auto foreign = world.CreateEntity("Crypt_ForeignResident");
    ARPG::ARPGDungeonSystem dungeon;
    ASSERT_TRUE(dungeon.Initialize(&context));
    const auto count = world.GetEntityCount();
    for (float dt : kFantasyInvalidDelta)
    {
        dungeon.Update(dt);
    }
    dungeon.Update(5.0f);
    dungeon.RebuildCryptKitAfterWorldLoad();
    EXPECT_EQ(world.GetEntityCount(), count);
    EXPECT_TRUE(world.GetRegistry().valid(foreign));
    FantasyFiniteScene(world);
    dungeon.Shutdown();
    dungeon.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(foreign));
}

TEST(Wave10BlenderFantasy_ArpgOverlappingOwnersTeardownIndependently)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    ARPG::ARPGDungeonSystem outgoing;
    ARPG::ARPGDungeonSystem incoming;
    ASSERT_TRUE(outgoing.Initialize(&context));
    const auto oneGeneration = world.GetEntityCount();
    EXPECT_EQ(oneGeneration, size_t{11});
    EXPECT_EQ(outgoing.GetCryptKitEntities().size(), size_t{11});
    EXPECT_TRUE(FantasyFind(world, "Crypt_Dais") == entt::null);
    EXPECT_TRUE(FantasyFind(world, "ARPG_MainCamera") == entt::null);
    ASSERT_TRUE(incoming.Initialize(&context));
    EXPECT_EQ(world.GetEntityCount(), oneGeneration * 2);
    outgoing.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), oneGeneration);
    FantasyRequireLandmark(world, "Crypt_Pillar_West");
    incoming.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_ArpgRegistryResetCannotRetireIncomingGeneration)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    ARPG::ARPGDungeonSystem outgoing;
    ARPG::ARPGDungeonSystem incoming;
    ASSERT_TRUE(outgoing.Initialize(&context));
    const auto count = world.GetEntityCount();
    world.GetRegistry().clear();
    ASSERT_TRUE(incoming.Initialize(&context));
    const auto pillar = FantasyFind(world, "Crypt_Pillar_West");
    ASSERT_TRUE(pillar != entt::null);
    outgoing.RebuildCryptKitAfterWorldLoad();
    outgoing.Shutdown();
    EXPECT_TRUE(world.GetRegistry().valid(pillar));
    EXPECT_EQ(world.GetEntityCount(), count);
    incoming.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_ArpgModuleCameraResizeAndDeltaLifecycle)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    const auto foreign = world.CreateEntity("ForeignModuleResident");
    // Main.cpp is compiled by the existing Wave6PublicSdkArpg translation unit.
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.GetMainCameraEntity().has_value());
    const auto camera = static_cast<EntityID>(*module.GetMainCameraEntity());
    ASSERT_TRUE(world.GetComponent<Camera>(camera) != nullptr);
    FantasyRequireLandmark(world, "Crypt_Dais");
    FantasyRequireLandmark(world, "ARPG_Actor_Hero", "Assets/Models/ARPG/Kit/hero_proxy.obj");
    for (float dt : kFantasyInvalidDelta)
    {
        module.OnUpdate(dt);
        module.OnFixedUpdate(dt);
    }
    module.OnUpdate(5.0f);
    module.OnResize(0, 0);
    module.OnResize(-1, -1);
    module.OnResize(1280, 720);
    FantasyFiniteScene(world);
    module.OnUnload();
    module.OnUnload();
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(foreign));
}

TEST(Wave10BlenderFantasy_ArpgModulePreservesHostCameraAcrossReload)
{
    World world;
    FantasyContext context;
    context.SetWorld(&world);
    const auto host = FantasyHostCamera(world);
    SparkGameARPGModule module;
    for (int reload = 0; reload < 2; ++reload)
    {
        ASSERT_TRUE(module.OnLoad(&context));
        module.OnUpdate(0.016f);
        FantasyExpectHostCamera(world, host);
        module.OnUnload();
        EXPECT_EQ(world.GetEntityCount(), size_t{1});
        FantasyExpectHostCamera(world, host);
    }
}

TEST(Wave10BlenderFantasy_MmoProcessionalHubLandmarksAndFiniteTints)
{
    FantasyMmo run;
    run.Start();
    FantasyRequireLandmark(run.world, "MMO_CentralFountain");
    FantasyRequireLandmark(run.world, "MMO_GrandGuildHall");
    FantasyRequireLandmark(run.world, "MMO_ProcessionalLamp_West");
    FantasyFiniteScene(run.world);
    const auto count = run.world.GetEntityCount();
    run.scene.SyncShowcaseHub(3, true, 5, 0, 2, true);
    EXPECT_EQ(run.world.GetEntityCount(), count);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_MmoHeadlessAndInitializeCreateNoHub)
{
    FantasyMmo run;
    ASSERT_TRUE(run.scene.Initialize(&run.context));
    run.context.headless = true;
    run.scene.SyncShowcaseHub(1, false);
    EXPECT_FALSE(run.scene.HasShowcaseHub());
    EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_MmoHostCameraAndForeignPropSurviveClear)
{
    FantasyMmo run;
    const auto host = FantasyHostCamera(run.world);
    const auto foreign = run.world.CreateEntity("ForeignHubResident");
    run.Start();
    run.scene.Update(0.1f);
    run.scene.SyncShowcaseHub(2, true, 5, 0, 3, true);
    FantasyExpectHostCamera(run.world, host);
    run.scene.ClearShowcaseHub();
    run.scene.Shutdown();
    EXPECT_EQ(run.world.GetEntityCount(), size_t{2});
    EXPECT_TRUE(run.world.GetRegistry().valid(foreign));
    FantasyExpectHostCamera(run.world, host);
}

TEST(Wave10BlenderFantasy_MmoInvalidDeltaLeavesCameraAndHeroFinite)
{
    FantasyMmo run;
    run.Start();
    const auto before = FantasyPose(run.world, "MMO_Hero_LocalChampion");
    const auto count = run.world.GetEntityCount();
    for (float dt : kFantasyInvalidDelta)
    {
        run.scene.Update(dt);
        run.scene.SyncShowcaseHub(1, false);
        EXPECT_NEAR(FantasyPose(run.world, "MMO_Hero_LocalChampion").position.y, before.position.y, 1.0e-6f);
    }
    run.scene.Update(5);
    run.scene.SyncShowcaseHub(1, false);
    EXPECT_EQ(run.world.GetEntityCount(), count);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_MmoDeltaClampsAtQuarterSecond)
{
    FantasyMmo large;
    FantasyMmo bounded;
    large.Start();
    bounded.Start();
    large.scene.Update(5);
    bounded.scene.Update(0.25f);
    large.scene.SyncShowcaseHub(1, false);
    bounded.scene.SyncShowcaseHub(1, false);
    EXPECT_NEAR(FantasyPose(large.world, "MMO_Hero_LocalChampion").position.y,
                FantasyPose(bounded.world, "MMO_Hero_LocalChampion").position.y, 1.0e-6f);
}

TEST(Wave10BlenderFantasy_MmoWorldSwapAndRepeatedShutdownRetireOwnedHub)
{
    World replacement;
    const auto sentinel = replacement.CreateEntity("ForeignHubReplacement");
    FantasyMmo run;
    const auto original = run.world.CreateEntity("ForeignHubOriginal");
    run.Start();
    run.context.SetWorld(&replacement);
    run.scene.SyncShowcaseHub(2, true, 3, 0, 2, true);
    EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(run.world.GetRegistry().valid(original));
    FantasyFiniteScene(replacement);
    run.scene.Shutdown();
    run.scene.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_TRUE(replacement.GetRegistry().valid(sentinel));
}

TEST(Wave10BlenderFantasy_OpenWorldFrontierHasThreeDepthLayers)
{
    FantasyFrontier run;
    run.Start();
    ASSERT_TRUE(run.scene.IsOpen());
    FantasyRequireLandmark(run.world, "OpenWorld_Watchtower");
    FantasyRequireLandmark(run.world, "OpenWorld_SunNeedle");
    FantasyRequireLandmark(run.world, "OpenWorld_PathfinderTent");
    FantasyRequireLandmark(run.world, "OpenWorld_Campfire");
    const auto explorer = FantasyPose(run.world, "OpenWorld_Explorer");
    const auto bridge = FantasyPose(run.world, "OpenWorld_Bridge");
    const auto arch = FantasyPose(run.world, "OpenWorld_RuinedArch");
    EXPECT_GT(bridge.position.z, explorer.position.z);
    EXPECT_GT(arch.position.z, bridge.position.z);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_OpenWorldHeadlessDoesNotOpenScene)
{
    FantasyFrontier run;
    run.context.headless = true;
    run.Start();
    EXPECT_FALSE(run.scene.IsOpen());
    EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
}

TEST(Wave10BlenderFantasy_OpenWorldHostMainCameraIsPreserved)
{
    FantasyFrontier run;
    const auto host = FantasyHostCamera(run.world);
    run.Start();
    EXPECT_TRUE(FantasyFind(run.world, "OpenWorld_MainCamera") == entt::null);
    run.player.SetPosition(4, 0, 3);
    run.scene.Update(run.player, 0.1f);
    FantasyExpectHostCamera(run.world, host);
    run.scene.Close();
    EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    FantasyExpectHostCamera(run.world, host);
}

TEST(Wave10BlenderFantasy_OpenWorldInvalidDeltaAndZeroResizeAreSafe)
{
    FantasyFrontier run;
    run.Start();
    const auto count = run.world.GetEntityCount();
    const auto before = FantasyPose(run.world, "OpenWorld_MainCamera");
    run.player.SetPosition(5, 0, 0);
    for (float dt : kFantasyInvalidDelta)
    {
        run.scene.Update(run.player, dt);
        EXPECT_NEAR(FantasyPose(run.world, "OpenWorld_MainCamera").position.x, before.position.x, 1.0e-6f);
    }
    run.scene.Resize(0, 0);
    run.scene.Resize(-1, -1);
    run.scene.Resize(1280, 720);
    EXPECT_EQ(run.world.GetEntityCount(), count);
    FantasyFiniteScene(run.world);
}

TEST(Wave10BlenderFantasy_OpenWorldFollowUsesElapsedTimeAndAnimationClamps)
{
    FantasyFrontier large;
    FantasyFrontier bounded;
    large.Start();
    bounded.Start();
    large.player.SetPosition(5, 0, 0);
    bounded.player.SetPosition(5, 0, 0);
    large.scene.Update(large.player, 5.0f);
    bounded.scene.Update(bounded.player, 0.25f);
    EXPECT_NEAR(FantasyPose(large.world, "OpenWorld_MainCamera").position.x, 5.0f, 0.001f);
    EXPECT_GT(FantasyPose(large.world, "OpenWorld_MainCamera").position.x,
              FantasyPose(bounded.world, "OpenWorld_MainCamera").position.x);
    EXPECT_NEAR(FantasyPose(large.world, "OpenWorld_Deer_0_Head").position.y,
                FantasyPose(bounded.world, "OpenWorld_Deer_0_Head").position.y, 1.0e-6f);
}

TEST(Wave10BlenderFantasy_OpenWorldReopenAndCloseHaveNoEntityLeak)
{
    FantasyFrontier run;
    const auto foreign = run.world.CreateEntity("ForeignFrontierResident");
    run.Start();
    const auto count = run.world.GetEntityCount();
    for (int reload = 0; reload < 3; ++reload)
    {
        run.scene.Open(run.context.GetTemplateSceneService(), run.player);
        EXPECT_EQ(run.world.GetEntityCount(), count);
        FantasyRequireLandmark(run.world, "OpenWorld_SunNeedle");
    }
    run.scene.Close();
    run.scene.Close();
    EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(run.world.GetRegistry().valid(foreign));
}

TEST(Wave10BlenderFantasy_OpenWorldWorldSwapRebuildsAndRetiresOldSession)
{
    World replacement;
    const auto sentinel = replacement.CreateEntity("ForeignFrontierReplacement");
    FantasyFrontier run;
    run.Start();
    run.context.SetWorld(&replacement);
    run.scene.Update(run.player, 0.016f);
    EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
    FantasyRequireLandmark(replacement, "OpenWorld_SunNeedle");
    run.scene.Close();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_TRUE(replacement.GetRegistry().valid(sentinel));
}
#endif
