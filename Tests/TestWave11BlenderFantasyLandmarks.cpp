/** @file TestWave11BlenderFantasyLandmarks.cpp
 * Landmark export integrity, unconditional staging queries and live ownership regressions.
 * The coordinator registers this file after integrating the Wave 11 shards.
 */
#include "TestFramework.h"
#include <Spark/JsonUtils.h>
#include "Core/FileIntegrity.h"

#include "../GameModules/SparkGameRPG/Source/World/RPGLandmarks.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGLandmarks.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWLandmarks.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOLandmarks.h"

#include <algorithm>
#include <array>
#include <cmath>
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
#include "../GameModules/SparkGameOpenWorld/Source/World/OWFrontierScene.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

namespace
{
    namespace fs = std::filesystem;
    using Json = Spark::Json::Value;

    fs::path LandmarkRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    std::string LandmarkRead(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.is_open());
        std::ostringstream text;
        text << input.rdbuf();
        ASSERT_FALSE(input.bad());
        return text.str();
    }

    fs::path LandmarkPath(std::string_view text)
    {
        ASSERT_FALSE(text.empty());
        const fs::path relative{std::string(text)};
        ASSERT_FALSE(relative.is_absolute());
        ASSERT_FALSE(relative.has_root_name());
        ASSERT_TRUE(text.find('\\') == std::string_view::npos);
        for (const auto& part : relative)
        {
            ASSERT_TRUE(part != ".." && part != ".");
        }
        const auto absolute = LandmarkRoot() / relative;
        ASSERT_TRUE(fs::is_regular_file(absolute));
        ASSERT_FALSE(fs::is_symlink(absolute));
        return absolute;
    }

    std::string LandmarkSha256(const fs::path& path)
    {
        std::string digest, error;
        ASSERT_TRUE(Spark::FileIntegrity::ComputeSha256(path, digest, error));
        EXPECT_TRUE(error.empty());
        return digest;
    }

    void LandmarkHash(const Json& record, const char* pathKey, const char* hashKey)
    {
        const auto path = LandmarkPath(record[pathKey].AsString());
        const auto expected = record[hashKey].AsString();
        ASSERT_EQ(expected.size(), size_t{64});
        EXPECT_EQ(LandmarkSha256(path), expected);
    }

    Json LandmarkManifest(std::string_view module)
    {
        Json manifest;
        ASSERT_TRUE(Spark::Json::ParseStrict(LandmarkRead(LandmarkRoot() / "Art/Blender" / module / "provenance.json"),
                                             &manifest));
        EXPECT_EQ(manifest["module"].AsString(), std::string(module));
        EXPECT_EQ(manifest["schema_version"].AsInt(), 1);
        EXPECT_EQ(manifest["blender_version"].AsString(), std::string("5.2.1 LTS"));
        ASSERT_TRUE(manifest["assets"].Size() > 0);
        return manifest;
    }

    Json LandmarkAsset(std::string_view module, std::string_view name)
    {
        const auto manifest = LandmarkManifest(module);
        Json result;
        size_t matches = 0;
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& asset = manifest["assets"][i];
            if (asset["name"].AsString() == name)
            {
                result = asset;
                ++matches;
            }
        }
        ASSERT_EQ(matches, size_t{1});
        return result;
    }

    struct LandmarkMesh
    {
        std::vector<std::array<double, 3>> vertices;
        size_t uvCount = 0;
        size_t normalCount = 0;
        size_t triangles = 0;
        double area = 0;
        std::set<std::string> materials;
        std::array<double, 3> low{INFINITY, INFINITY, INFINITY};
        std::array<double, 3> high{-INFINITY, -INFINITY, -INFINITY};
    };

    LandmarkMesh LandmarkParse(const Json& record)
    {
        const auto path = LandmarkPath(record["obj_path"].AsString());
        const auto mtl = LandmarkPath(record["mtl_path"].AsString());
        EXPECT_EQ(mtl, path.parent_path() / (path.stem().string() + ".mtl"));
        std::set<std::string> definedMaterials;
        std::istringstream library(LandmarkRead(mtl));
        std::string line;
        while (std::getline(library, line))
        {
            std::istringstream row(line);
            std::string kind, name;
            row >> kind;
            if (kind == "newmtl")
            {
                ASSERT_TRUE(static_cast<bool>(row >> name));
                EXPECT_TRUE(definedMaterials.insert(name).second);
            }
            else if (kind == "Kd" || kind == "Ks" || kind == "Ka" || kind == "Ke")
            {
                double value = 0;
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> value));
                    EXPECT_TRUE(std::isfinite(value));
                }
            }
        }
        ASSERT_FALSE(definedMaterials.empty());
        LandmarkMesh mesh;
        std::ifstream input(path);
        ASSERT_TRUE(input.is_open());
        size_t libraries = 0;
        std::string activeMaterial;
        while (std::getline(input, line))
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "v" || kind == "vn" || kind == "vt")
            {
                std::array<double, 3> value{};
                for (size_t axis = 0; axis < (kind == "vt" ? size_t{2} : size_t{3}); ++axis)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> value[axis]));
                    ASSERT_TRUE(std::isfinite(value[axis]));
                    EXPECT_LT(std::abs(value[axis]), 10000.0);
                }
                if (kind == "v")
                {
                    mesh.vertices.push_back(value);
                    for (size_t axis = 0; axis < 3; ++axis)
                    {
                        mesh.low[axis] = (std::min)(mesh.low[axis], value[axis]);
                        mesh.high[axis] = (std::max)(mesh.high[axis], value[axis]);
                    }
                }
                else if (kind == "vt")
                {
                    ++mesh.uvCount;
                    EXPECT_GE(value[0], -1.0e-5);
                    EXPECT_LE(value[0], 1.00001);
                    EXPECT_GE(value[1], -1.0e-5);
                    EXPECT_LE(value[1], 1.00001);
                }
                else
                {
                    ++mesh.normalCount;
                    EXPECT_NEAR(value[0] * value[0] + value[1] * value[1] + value[2] * value[2], 1.0, 0.002);
                }
            }
            else if (kind == "mtllib")
            {
                std::string name;
                ASSERT_TRUE(static_cast<bool>(row >> name));
                EXPECT_EQ(name, path.stem().string() + ".mtl");
                ++libraries;
            }
            else if (kind == "usemtl")
            {
                ASSERT_TRUE(static_cast<bool>(row >> activeMaterial));
                ASSERT_TRUE(definedMaterials.contains(activeMaterial));
            }
            else if (kind == "f")
            {
                ASSERT_FALSE(activeMaterial.empty());
                mesh.materials.insert(activeMaterial);
                std::array<size_t, 3> indices{};
                for (size_t corner = 0; corner < 3; ++corner)
                {
                    std::string token;
                    ASSERT_TRUE(static_cast<bool>(row >> token));
                    ASSERT_EQ(std::count(token.begin(), token.end(), '/'), 2);
                    std::replace(token.begin(), token.end(), '/', ' ');
                    std::istringstream values(token);
                    size_t vertex = 0, uv = 0, normal = 0;
                    ASSERT_TRUE(static_cast<bool>(values >> vertex >> uv >> normal));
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
                const double squaredArea = x * x + y * y + z * z;
                EXPECT_GT(squaredArea, 1.0e-20);
                mesh.area += std::sqrt(squaredArea) * 0.5;
                ++mesh.triangles;
            }
        }
        EXPECT_EQ(libraries, size_t{1});
        EXPECT_GT(mesh.uvCount, size_t{0});
        EXPECT_GT(mesh.normalCount, size_t{0});
        EXPECT_GT(mesh.triangles, size_t{0});
        EXPECT_TRUE(std::isfinite(mesh.area));
        EXPECT_GT(mesh.area, 0.0);
        EXPECT_EQ(mesh.triangles, static_cast<size_t>(record["triangle_count"].AsInt()));
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_GT(mesh.high[axis], mesh.low[axis]);
            EXPECT_NEAR(mesh.low[axis], record["bounds"]["min"][axis].AsNumber(), 1.0e-5);
            EXPECT_NEAR(mesh.high[axis], record["bounds"]["max"][axis].AsNumber(), 1.0e-5);
        }
        return mesh;
    }

    void LandmarkCheckGeometry(std::string_view module, const char* name)
    {
        const auto asset = LandmarkAsset(module, name);
        const auto mesh = LandmarkParse(asset);
        EXPECT_EQ(fs::path(asset["obj_path"].AsString()).stem().string(), std::string(name));
        EXPECT_GE(mesh.materials.size(), size_t{2});
        EXPECT_NEAR(mesh.low[1], 0.0, 1.0e-5);
        EXPECT_LE(mesh.triangles, static_cast<size_t>(asset["triangle_budget"].AsInt()));
    }

    void LandmarkCheckHashes(std::string_view module, const char* name)
    {
        const auto asset = LandmarkAsset(module, name);
        for (const auto& record : {asset, asset["variants"]["lod1"], asset["variants"]["collision"]})
        {
            LandmarkHash(record, "obj_path", "obj_sha256");
            LandmarkHash(record, "mtl_path", "mtl_sha256");
        }
    }

    void LandmarkCheckVariants(std::string_view module, const char* name)
    {
        const auto asset = LandmarkAsset(module, name);
        const auto& lod = asset["variants"]["lod1"];
        const auto& collision = asset["variants"]["collision"];
        EXPECT_EQ(fs::path(lod["obj_path"].AsString()).stem().string(), std::string(name) + "_lod1");
        EXPECT_EQ(fs::path(collision["obj_path"].AsString()).stem().string(), std::string(name) + "_collision");
        const auto reduced = LandmarkParse(lod);
        const auto proxy = LandmarkParse(collision);
        EXPECT_GE(reduced.materials.size(), size_t{2});
        EXPECT_GT(reduced.triangles, size_t{0});
        EXPECT_LT(reduced.triangles, static_cast<size_t>(asset["triangle_count"].AsInt()));
        EXPECT_LE(reduced.triangles * 5, static_cast<size_t>(asset["triangle_count"].AsInt()) * 2);
        EXPECT_NEAR(reduced.low[1], 0.0, 0.04);
        EXPECT_LE(proxy.triangles, static_cast<size_t>(collision["triangle_cap"].AsInt()));
        EXPECT_LE(proxy.triangles, size_t{200});
        EXPECT_NEAR(proxy.low[1], 0.0, 1.0e-5);
        EXPECT_TRUE(collision["kind"].AsString() == "hull" || collision["kind"].AsString() == "box");
    }

    void LandmarkCheckSources(std::string_view module)
    {
        const auto manifest = LandmarkManifest(module);
        LandmarkHash(manifest["blend"], "path", "sha256");
        for (const char* key : {"author_script", "library", "license"})
        {
            // validate_kit.py hashes source bytes on the authoring workstation. Git may convert LF/CRLF.
            LandmarkPath(manifest[key]["path"].AsString());
            const auto digest = manifest[key]["sha256"].AsString();
            ASSERT_EQ(digest.size(), size_t{64});
            EXPECT_TRUE(std::all_of(
                digest.begin(), digest.end(), [](char character)
                { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }));
        }
        EXPECT_EQ(manifest["library"]["path"].AsString(), std::string("tools/blender/spark_kit.py"));
        EXPECT_EQ(manifest["license"]["name"].AsString(), std::string("Spark Open License 1.0"));
        EXPECT_EQ(manifest["blend"]["scene_sha256"].AsString().size(), size_t{64});
        std::set<std::string> names;
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            EXPECT_TRUE(names.insert(manifest["assets"][i]["name"].AsString()).second);
        }
    }

    void LandmarkLegacy(std::string_view module, std::initializer_list<const char*> names)
    {
        for (const char* name : names)
        {
            const auto asset = LandmarkAsset(module, name);
            LandmarkHash(asset, "obj_path", "obj_sha256");
            const auto mesh = LandmarkParse(asset);
            EXPECT_LE(mesh.triangles, static_cast<size_t>(asset["triangle_budget"].AsInt()));
            EXPECT_NEAR(mesh.low[1], 0.0, 1.0e-5);
        }
    }

    template <typename Layout> void LandmarkCheckLayout(const Layout& layout)
    {
        ASSERT_EQ(layout.size(), size_t{3});
        std::set<std::string> names;
        std::set<std::string> paths;
        std::set<int> zones;
        for (const auto& entry : layout)
        {
            ASSERT_TRUE(IsValid(entry));
            const auto path = LandmarkPath(entry.path);
            EXPECT_EQ(path.extension().string(), std::string(".obj"));
            EXPECT_TRUE(std::string_view(entry.path).starts_with("Assets/Models/"));
            EXPECT_TRUE(paths.insert(entry.path).second);
            EXPECT_TRUE(names.insert(entry.name).second);
            zones.insert(static_cast<int>(entry.zone));
            for (float value : {entry.x, entry.y, entry.z, entry.yaw, entry.scale})
            {
                EXPECT_TRUE(std::isfinite(value));
                EXPECT_LE(std::abs(value), 1000.0f);
            }
            EXPECT_GT(entry.scale, 0.0f);
            EXPECT_GE(entry.y, 0.0f);
        }
        EXPECT_EQ(zones.size(), size_t{3});
        EXPECT_TRUE(zones.contains(0) && zones.contains(1) && zones.contains(2));
        // Separate the full footprints. Checking only origins misses overlapping architecture.
        for (size_t i = 0; i < layout.size(); ++i)
        {
            const auto a = BoundsFor(layout[i]);
            for (size_t j = i + 1; j < layout.size(); ++j)
            {
                const auto b = BoundsFor(layout[j]);
                EXPECT_TRUE(a.maxX < b.minX || b.maxX < a.minX || a.maxZ < b.minZ || b.maxZ < a.minZ);
            }
        }
    }

    template <typename Layout>
    void LandmarkCheckPlacedBounds(std::string_view module, std::string_view prefix, const Layout& layout)
    {
        for (const auto& entry : layout)
        {
            ASSERT_TRUE(IsValid(entry));
            const auto stem = fs::path(entry.path).stem().string();
            EXPECT_TRUE(stem.starts_with(prefix));
            const auto asset = LandmarkAsset(module, stem);
            EXPECT_EQ(asset["obj_path"].AsString(), std::string(entry.path));
            const double angle = static_cast<double>(entry.yaw) * 3.14159265358979323846 / 180.0;
            const double cosine = std::cos(angle), sine = std::sin(angle);
            const auto bounds = BoundsFor(entry);
            EXPECT_LT(bounds.minX, bounds.maxX);
            EXPECT_LT(bounds.minY, bounds.maxY);
            EXPECT_LT(bounds.minZ, bounds.maxZ);
            EXPECT_NEAR(bounds.minY, entry.y, 1.0e-5);
            for (int corner = 0; corner < 8; ++corner)
            {
                const double x = asset["bounds"][(corner & 1) ? "max" : "min"][0].AsNumber() * entry.scale;
                const double y = asset["bounds"][(corner & 2) ? "max" : "min"][1].AsNumber() * entry.scale;
                const double z = asset["bounds"][(corner & 4) ? "max" : "min"][2].AsNumber() * entry.scale;
                const double worldX = entry.x + x * cosine + z * sine;
                const double worldY = entry.y + y;
                const double worldZ = entry.z - x * sine + z * cosine;
                for (double world : {worldX, worldY, worldZ})
                {
                    EXPECT_TRUE(std::isfinite(world));
                    EXPECT_LT(std::abs(world), 2000.0);
                }
                EXPECT_GE(worldX, bounds.minX - 1.0e-4);
                EXPECT_LE(worldX, bounds.maxX + 1.0e-4);
                EXPECT_GE(worldY, bounds.minY - 1.0e-4);
                EXPECT_LE(worldY, bounds.maxY + 1.0e-4);
                EXPECT_GE(worldZ, bounds.minZ - 1.0e-4);
                EXPECT_LE(worldZ, bounds.maxZ + 1.0e-4);
            }
            EXPECT_NEAR(asset["bounds"]["min"][1].AsNumber() * entry.scale + entry.y, entry.y, 1.0e-5);
            EXPECT_GT(asset["bounds"]["max"][1].AsNumber() * entry.scale + entry.y, entry.y);
        }
    }

    template <typename Layout> void LandmarkRejectsInvalidDescriptors(const Layout& layout)
    {
        auto rejected = layout.front();
        rejected.path = nullptr;
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.name = nullptr;
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.path = "Assets/Models/../foreign.obj";
        EXPECT_FALSE(IsValid(rejected));
        rejected.path = "Assets/Models/invalid.fbx";
        EXPECT_FALSE(IsValid(rejected));
        rejected.path = "Assets/Models/other.obj";
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.x = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.yaw = std::numeric_limits<float>::infinity();
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.scale = 0.0f;
        EXPECT_FALSE(IsValid(rejected));
        rejected.scale = -1.0f;
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.height = -1.0f;
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.r = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.emissive = -1.0f;
        EXPECT_FALSE(IsValid(rejected));
        rejected = layout.front();
        rejected.z = 10000.0f;
        EXPECT_FALSE(IsValid(rejected));
        EXPECT_TRUE(IsValid(layout.front()));
    }

#ifdef SPARK_TEST_HAS_IMGUI
    class LandmarkContext final : public EngineContext
    {
      public:
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct LandmarkRpg
    {
        World world;
        LandmarkContext context;
        RPG::RPGWorldSetup scene;
        LandmarkRpg() { context.SetWorld(&world); }
        ~LandmarkRpg() { Stop(); }
        void Start()
        {
            ASSERT_TRUE(scene.Initialize(&context));
            Tick();
        }
        void Tick() { scene.SyncShowcaseScene(1, false); }
        void Stop() { scene.Shutdown(); }
    };

    struct LandmarkArpg
    {
        World world;
        LandmarkContext context;
        SparkGameARPGModule scene;
        LandmarkArpg() { context.SetWorld(&world); }
        ~LandmarkArpg() { Stop(); }
        void Start() { ASSERT_TRUE(scene.OnLoad(&context)); }
        void Tick() { scene.OnUpdate(0.016f); }
        void Stop() { scene.OnUnload(); }
    };

    struct LandmarkOpenWorld
    {
        World world;
        LandmarkContext context;
        OpenWorld::OWPlayerSystem player;
        OpenWorld::OWFrontierScene scene;
        LandmarkOpenWorld() { context.SetWorld(&world); }
        ~LandmarkOpenWorld() { Stop(); }
        void Start()
        {
            ASSERT_TRUE(player.Initialize(&context));
            scene.Open(context.GetTemplateSceneService(), player, context.headless, &context);
        }
        void Tick() { scene.Update(player, 0.016f); }
        void Stop()
        {
            scene.Close();
            player.Shutdown();
        }
    };

    struct LandmarkMmo
    {
        World world;
        LandmarkContext context;
        MMO::MMOWorldSetup scene;
        LandmarkMmo() { context.SetWorld(&world); }
        ~LandmarkMmo() { Stop(); }
        void Start()
        {
            ASSERT_TRUE(scene.Initialize(&context));
            Tick();
        }
        void Tick() { scene.SyncShowcaseHub(1, false); }
        void Stop() { scene.Shutdown(); }
    };

    template <typename Layout> void LandmarkExpectLive(World& world, const Layout& layout)
    {
        for (const auto& entry : layout)
        {
            size_t matches = 0;
            for (const auto id : world.GetEntitiesWith<MeshRenderer>())
            {
                const auto* renderer = world.GetComponent<MeshRenderer>(id);
                ASSERT_TRUE(renderer != nullptr);
                if (renderer->meshPath != entry.path)
                {
                    continue;
                }
                ++matches;
                EXPECT_TRUE(renderer->visible);
                const auto* transform = world.GetComponent<Transform>(id);
                ASSERT_TRUE(transform != nullptr);
                EXPECT_NEAR(transform->position.x, entry.x, 1.0e-5f);
                EXPECT_NEAR(transform->position.y, entry.y, 1.0e-5f);
                EXPECT_NEAR(transform->position.z, entry.z, 1.0e-5f);
                EXPECT_NEAR(transform->rotation.y, entry.yaw, 1.0e-5f);
                EXPECT_NEAR(transform->scale.x, entry.scale, 1.0e-5f);
                EXPECT_NEAR(transform->scale.y, entry.scale, 1.0e-5f);
                EXPECT_NEAR(transform->scale.z, entry.scale, 1.0e-5f);
                EXPECT_TRUE(std::isfinite(renderer->baseColorTint.x) && std::isfinite(renderer->baseColorTint.y) &&
                            std::isfinite(renderer->baseColorTint.z) && std::isfinite(renderer->baseColorTint.w));
                EXPECT_NEAR(renderer->baseColorTint.x, entry.r, 1.0e-5f);
                EXPECT_NEAR(renderer->baseColorTint.y, entry.g, 1.0e-5f);
                EXPECT_NEAR(renderer->baseColorTint.z, entry.b, 1.0e-5f);
                EXPECT_TRUE(std::isfinite(renderer->emissive));
                EXPECT_NEAR(renderer->emissive, entry.emissive, 1.0e-5f);
            }
            EXPECT_EQ(matches, size_t{1});
        }
    }

    template <typename Fixture, typename Layout> void LandmarkIdempotent(const Layout& layout)
    {
        Fixture run;
        const auto foreign = run.world.CreateEntity("Wave11ForeignResident");
        run.Start();
        const auto count = run.world.GetEntityCount();
        LandmarkExpectLive(run.world, layout);
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            run.Tick();
            EXPECT_EQ(run.world.GetEntityCount(), count);
            LandmarkExpectLive(run.world, layout);
        }
        run.Stop();
        run.Stop();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
        EXPECT_TRUE(run.world.GetRegistry().valid(foreign));
        run.Start();
        LandmarkExpectLive(run.world, layout);
        run.Stop();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
    }

    template <typename Fixture, typename Layout> void LandmarkWorldSwap(const Layout& layout)
    {
        World replacement;
        const auto replacementForeign = replacement.CreateEntity("Wave11ReplacementForeign");
        Fixture run;
        const auto originalForeign = run.world.CreateEntity("Wave11OriginalForeign");
        run.Start();
        run.context.SetWorld(&replacement);
        run.Tick();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
        EXPECT_TRUE(run.world.GetRegistry().valid(originalForeign));
        LandmarkExpectLive(replacement, layout);
        run.Tick();
        LandmarkExpectLive(replacement, layout);
        run.Stop();
        run.Stop();
        EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
        EXPECT_TRUE(replacement.GetRegistry().valid(replacementForeign));
    }

    template <typename Fixture> void LandmarkHeadless()
    {
        Fixture run;
        run.context.headless = true;
        run.Start();
        run.Tick();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
        run.Stop();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
    }

    template <typename Fixture> void LandmarkHostCamera()
    {
        Fixture run;
        World& world = run.world;
        const auto host = world.CreateEntity("Wave11HostCamera");
        world.AddComponent<Camera>(host).isMainCamera = true;
        world.AddComponent<Transform>(host).position = {13, 19, -23};
        run.Start();
        run.Tick();
        const auto* camera = world.GetComponent<Camera>(host);
        const auto* transform = world.GetComponent<Transform>(host);
        ASSERT_TRUE(camera && transform && camera->isMainCamera);
        EXPECT_NEAR(transform->position.x, 13, 1.0e-5f);
        EXPECT_NEAR(transform->position.y, 19, 1.0e-5f);
        EXPECT_NEAR(transform->position.z, -23, 1.0e-5f);
        run.Stop();
        EXPECT_EQ(run.world.GetEntityCount(), size_t{1});
        EXPECT_TRUE(run.world.GetRegistry().valid(host));
        ASSERT_TRUE(world.GetComponent<Camera>(host) != nullptr);
        EXPECT_TRUE(world.GetComponent<Camera>(host)->isMainCamera);
    }
#endif
} // namespace

TEST(Wave11BlenderFantasy_RpgCitadelGatehouseGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameRPG", "rpg_citadel_gatehouse");
}

TEST(Wave11BlenderFantasy_RpgCitadelGatehouseProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameRPG", "rpg_citadel_gatehouse");
}

TEST(Wave11BlenderFantasy_RpgCitadelGatehouseLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameRPG", "rpg_citadel_gatehouse");
}

TEST(Wave11BlenderFantasy_RpgSunspireGazeboGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameRPG", "rpg_sunspire_gazebo");
}

TEST(Wave11BlenderFantasy_RpgSunspireGazeboProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameRPG", "rpg_sunspire_gazebo");
}

TEST(Wave11BlenderFantasy_RpgSunspireGazeboLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameRPG", "rpg_sunspire_gazebo");
}

TEST(Wave11BlenderFantasy_RpgBlacksmithForgeHearthGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameRPG", "rpg_blacksmith_forge_hearth");
}

TEST(Wave11BlenderFantasy_RpgBlacksmithForgeHearthProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameRPG", "rpg_blacksmith_forge_hearth");
}

TEST(Wave11BlenderFantasy_RpgBlacksmithForgeHearthLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameRPG", "rpg_blacksmith_forge_hearth");
}

TEST(Wave11BlenderFantasy_RpgManifestSourceDigests)
{
    LandmarkCheckSources("SparkGameRPG");
}

TEST(Wave11BlenderFantasy_RpgThreeZoneLayoutPathsAndFiniteTransforms)
{
    LandmarkCheckLayout(RPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_RpgPlacedLandmarkBounds)
{
    LandmarkCheckPlacedBounds("SparkGameRPG", "rpg_", RPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_RpgPreservesWave10AssetIdsAndContracts)
{
    LandmarkLegacy("SparkGameRPG", {"village_well", "quest_signpost", "treasure_chest", "wall_sconce", "barrel",
                                    "dungeon_arch", "hearth_brazier", "oath_altar", "village_cottage"});
}

TEST(Wave11BlenderFantasy_ArpgOssuaryArchwayGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameARPG", "arpg_ossuary_archway");
}

TEST(Wave11BlenderFantasy_ArpgOssuaryArchwayProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameARPG", "arpg_ossuary_archway");
}

TEST(Wave11BlenderFantasy_ArpgOssuaryArchwayLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameARPG", "arpg_ossuary_archway");
}

TEST(Wave11BlenderFantasy_ArpgRunicRitualDaisGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameARPG", "arpg_runic_ritual_dais");
}

TEST(Wave11BlenderFantasy_ArpgRunicRitualDaisProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameARPG", "arpg_runic_ritual_dais");
}

TEST(Wave11BlenderFantasy_ArpgRunicRitualDaisLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameARPG", "arpg_runic_ritual_dais");
}

TEST(Wave11BlenderFantasy_ArpgChainedReliquaryThroneGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameARPG", "arpg_chained_reliquary_throne");
}

TEST(Wave11BlenderFantasy_ArpgChainedReliquaryThroneProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameARPG", "arpg_chained_reliquary_throne");
}

TEST(Wave11BlenderFantasy_ArpgChainedReliquaryThroneLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameARPG", "arpg_chained_reliquary_throne");
}

TEST(Wave11BlenderFantasy_ArpgManifestSourceDigests)
{
    LandmarkCheckSources("SparkGameARPG");
}

TEST(Wave11BlenderFantasy_ArpgThreeZoneLayoutPathsAndFiniteTransforms)
{
    LandmarkCheckLayout(ARPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_ArpgPlacedLandmarkBounds)
{
    LandmarkCheckPlacedBounds("SparkGameARPG", "arpg_", ARPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_ArpgPreservesWave10AssetIdsAndContracts)
{
    LandmarkLegacy("SparkGameARPG",
                   {"spike_trap", "destructible_urn", "loot_pile", "portal_gate", "crypt_pillar", "rune_shrine",
                    "boss_dais", "reliquary_chest", "crypt_brazier", "hero_proxy", "enemy_proxy"});
}

TEST(Wave11BlenderFantasy_OpenWorldStoneAqueductSpanGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameOpenWorld", "ow_stone_aqueduct_span");
}

TEST(Wave11BlenderFantasy_OpenWorldStoneAqueductSpanProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameOpenWorld", "ow_stone_aqueduct_span");
}

TEST(Wave11BlenderFantasy_OpenWorldStoneAqueductSpanLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameOpenWorld", "ow_stone_aqueduct_span");
}

TEST(Wave11BlenderFantasy_OpenWorldWindcrestSignalBeaconGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameOpenWorld", "ow_windcrest_signal_beacon");
}

TEST(Wave11BlenderFantasy_OpenWorldWindcrestSignalBeaconProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameOpenWorld", "ow_windcrest_signal_beacon");
}

TEST(Wave11BlenderFantasy_OpenWorldWindcrestSignalBeaconLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameOpenWorld", "ow_windcrest_signal_beacon");
}

TEST(Wave11BlenderFantasy_OpenWorldWayfarerCoveredShrineGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameOpenWorld", "ow_wayfarer_covered_shrine");
}

TEST(Wave11BlenderFantasy_OpenWorldWayfarerCoveredShrineProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameOpenWorld", "ow_wayfarer_covered_shrine");
}

TEST(Wave11BlenderFantasy_OpenWorldWayfarerCoveredShrineLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameOpenWorld", "ow_wayfarer_covered_shrine");
}

TEST(Wave11BlenderFantasy_OpenWorldManifestSourceDigests)
{
    LandmarkCheckSources("SparkGameOpenWorld");
}

TEST(Wave11BlenderFantasy_OpenWorldThreeZoneLayoutPathsAndFiniteTransforms)
{
    LandmarkCheckLayout(OWLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_OpenWorldPlacedLandmarkBounds)
{
    LandmarkCheckPlacedBounds("SparkGameOpenWorld", "ow_", OWLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_OpenWorldPreservesWave10AssetIdsAndContracts)
{
    LandmarkLegacy("SparkGameOpenWorld", {"watchtower", "bridge_segment", "ruined_arch", "sun_needle",
                                          "pathfinder_tent", "campfire", "high_pass"});
}

TEST(Wave11BlenderFantasy_MmoGrandAetherPortalGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameMMO", "mmo_grand_aether_portal");
}

TEST(Wave11BlenderFantasy_MmoGrandAetherPortalProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameMMO", "mmo_grand_aether_portal");
}

TEST(Wave11BlenderFantasy_MmoGrandAetherPortalLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameMMO", "mmo_grand_aether_portal");
}

TEST(Wave11BlenderFantasy_MmoGuildHeraldPavilionGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameMMO", "mmo_guild_herald_pavilion");
}

TEST(Wave11BlenderFantasy_MmoGuildHeraldPavilionProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameMMO", "mmo_guild_herald_pavilion");
}

TEST(Wave11BlenderFantasy_MmoGuildHeraldPavilionLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameMMO", "mmo_guild_herald_pavilion");
}

TEST(Wave11BlenderFantasy_MmoSkyshipMooringPylonGeometryMaterialsGrounding)
{
    LandmarkCheckGeometry("SparkGameMMO", "mmo_skyship_mooring_pylon");
}

TEST(Wave11BlenderFantasy_MmoSkyshipMooringPylonProvenanceHashes)
{
    LandmarkCheckHashes("SparkGameMMO", "mmo_skyship_mooring_pylon");
}

TEST(Wave11BlenderFantasy_MmoSkyshipMooringPylonLodCollisionStreams)
{
    LandmarkCheckVariants("SparkGameMMO", "mmo_skyship_mooring_pylon");
}

TEST(Wave11BlenderFantasy_MmoManifestSourceDigests)
{
    LandmarkCheckSources("SparkGameMMO");
}

TEST(Wave11BlenderFantasy_MmoThreeZoneLayoutPathsAndFiniteTransforms)
{
    LandmarkCheckLayout(MMOLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_MmoPlacedLandmarkBounds)
{
    LandmarkCheckPlacedBounds("SparkGameMMO", "mmo_", MMOLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_MmoPreservesWave10AssetIdsAndContracts)
{
    LandmarkLegacy("SparkGameMMO", {"quest_board", "vendor_stall", "portal_ring", "guild_waystone", "plaza_lamp"});
}

TEST(Wave11BlenderFantasy_RpgRejectsInvalidLandmarkDescriptors)
{
    LandmarkRejectsInvalidDescriptors(RPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_ArpgRejectsInvalidLandmarkDescriptors)
{
    LandmarkRejectsInvalidDescriptors(ARPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_OpenWorldRejectsInvalidLandmarkDescriptors)
{
    LandmarkRejectsInvalidDescriptors(OWLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_MmoRejectsInvalidLandmarkDescriptors)
{
    LandmarkRejectsInvalidDescriptors(MMOLandmarks::Layout);
}

#ifdef SPARK_TEST_HAS_IMGUI

TEST(Wave11BlenderFantasy_RpgLiveLandmarksSpawnAndRetireIdempotently)
{
    LandmarkIdempotent<LandmarkRpg>(RPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_RpgLiveLandmarksWorldSwapSafety)
{
    LandmarkWorldSwap<LandmarkRpg>(RPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_RpgHeadlessSkipsAllShowcaseLandmarks)
{
    LandmarkHeadless<LandmarkRpg>();
}

TEST(Wave11BlenderFantasy_RpgHostMainCameraPreservedWithLandmarks)
{
    LandmarkHostCamera<LandmarkRpg>();
}

TEST(Wave11BlenderFantasy_ArpgLiveLandmarksSpawnAndRetireIdempotently)
{
    LandmarkIdempotent<LandmarkArpg>(ARPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_ArpgLiveLandmarksWorldSwapSafety)
{
    LandmarkWorldSwap<LandmarkArpg>(ARPGLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_ArpgHeadlessSkipsAllShowcaseLandmarks)
{
    LandmarkHeadless<LandmarkArpg>();
}

TEST(Wave11BlenderFantasy_ArpgHostMainCameraPreservedWithLandmarks)
{
    LandmarkHostCamera<LandmarkArpg>();
}

TEST(Wave11BlenderFantasy_OpenWorldLiveLandmarksSpawnAndRetireIdempotently)
{
    LandmarkIdempotent<LandmarkOpenWorld>(OWLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_OpenWorldLiveLandmarksWorldSwapSafety)
{
    LandmarkWorldSwap<LandmarkOpenWorld>(OWLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_OpenWorldHeadlessSkipsAllShowcaseLandmarks)
{
    LandmarkHeadless<LandmarkOpenWorld>();
}

TEST(Wave11BlenderFantasy_OpenWorldHostMainCameraPreservedWithLandmarks)
{
    LandmarkHostCamera<LandmarkOpenWorld>();
}

TEST(Wave11BlenderFantasy_MmoLiveLandmarksSpawnAndRetireIdempotently)
{
    LandmarkIdempotent<LandmarkMmo>(MMOLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_MmoLiveLandmarksWorldSwapSafety)
{
    LandmarkWorldSwap<LandmarkMmo>(MMOLandmarks::Layout);
}

TEST(Wave11BlenderFantasy_MmoHeadlessSkipsAllShowcaseLandmarks)
{
    LandmarkHeadless<LandmarkMmo>();
}

TEST(Wave11BlenderFantasy_MmoHostMainCameraPreservedWithLandmarks)
{
    LandmarkHostCamera<LandmarkMmo>();
}
#endif
