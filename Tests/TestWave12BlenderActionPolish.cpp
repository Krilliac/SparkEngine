// Wave 12 action-kit export contracts and production lifetime telemetry regressions.
#include "TestFramework.h"
#include "Core/FileIntegrity.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Engine/ECS/Components.h" // Concrete test fixture. Modules use only the public World bridges.
#include <Spark/JsonUtils.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/Version.h>
#include "Core/EngineContext.h"
#include "../GameModules/SparkGameFPS/Source/Game/FPSTrainingKitPlacements.h"
#ifdef SPARK_TEST_HAS_GAME_MODULES
#include "Core/ModuleManager.h"
#include "Fixtures/ScopedUnboundedFileSize.h"
#endif
#include "../GameModules/SparkGame/Source/Core/GameplayShowcase.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGamePlatformer/Source/Checkpoint/PlatformerCheckpointSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Collectible/PlatformerCollectibleSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Core/PlatformerLevelFlow.h"
#include "../GameModules/SparkGamePlatformer/Source/Hazard/PlatformerHazardSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Level/PlatformerLevelSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Player/PlatformerPlayerController.h"
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Command/RTSCommandSystem.h"
#include "../GameModules/SparkGameRTS/Source/Demo/RTSDemoPresentation.h"
#include "../GameModules/SparkGameRTS/Source/FogOfWar/RTSFogOfWarSystem.h"
#include "../GameModules/SparkGameRTS/Source/Match/RTSMatchSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Simulation/RTSSkirmishSimulation.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#include "../GameModules/SparkGameRacing/Source/HUD/RacingHUDSystem.h"
#include "../GameModules/SparkGameMMO/Source/UI/MMOLoginUI.h"
#include <Spark/UiTheme.h>
#include <imgui_internal.h>
#endif
#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include "Engine/Scripting/AngelScriptEngine.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Wave12Action
{
    namespace fs = std::filesystem;
    using Json = Spark::Json::Value;
    struct Kit
    {
        const char* module;
        const char* category;
        const char* author;
        const char* landmark;
        size_t minimumAssets;
    };
    constexpr std::array<Kit, 7> Kits{{
        {"SparkGame", "Showcase", "showcase", "showcase_foucault_pendulum", 9},
        {"SparkGameFPS", "FPS", "fps", "fps_range_target_carousel", 9},
        {"SparkGameMMOFPS", "MMOFPS", "mmofps", "tf_field_power_turbine", 12},
        {"SparkGameRTS", "RTS", "rts", "rts_crystal_extractor", 16},
        {"SparkGameRacing", "Racing", "racing", "racing_split_time_tower", 11},
        {"SparkGamePlatformer", "Platformer", "platformer", "platformer_windmill_lift", 12},
        {"SparkGameVisualScript", "VisualScript", "visualscript", "vs_rotary_signal_router", 9},
    }};

    fs::path Root()
    {
#ifdef SPARK_TEST_SOURCE_DIR
        const fs::path configured(SPARK_TEST_SOURCE_DIR);
        if (fs::is_regular_file(configured / "Art/Blender/SparkGame/provenance.json"))
        {
            return configured;
        }
#endif
        for (auto path : {fs::absolute(fs::path(__FILE__)).parent_path(), fs::current_path()})
        {
            while (!path.empty())
            {
                if (fs::is_regular_file(path / "Art/Blender/SparkGame/provenance.json"))
                {
                    return path;
                }
                const auto parent = path.parent_path();
                if (parent == path)
                {
                    break;
                }
                path = parent;
            }
        }
        throw std::runtime_error("Cannot locate the Wave 12 source checkout");
    }

    std::string Read(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        ASSERT_TRUE(stream.is_open());
        std::ostringstream result;
        result << stream.rdbuf();
        return result.str();
    }

    Json Manifest(const Kit& kit)
    {
        Json document;
        std::string error;
        ASSERT_TRUE(
            Spark::Json::ParseStrict(Read(Root() / "Art/Blender" / kit.module / "provenance.json"), &document, &error));
        ASSERT_TRUE(document["assets"].IsArray());
        return document;
    }

    fs::path RelativePath(const std::string& text, std::string_view prefix)
    {
        const fs::path relative(text);
        ASSERT_FALSE(text.empty());
        ASSERT_FALSE(relative.is_absolute());
        ASSERT_TRUE(text.find('\\') == std::string::npos);
        ASSERT_TRUE(text.starts_with(prefix));
        for (const auto& part : relative)
        {
            ASSERT_TRUE(part != "..");
        }
        const auto path = Root() / relative;
        ASSERT_TRUE(fs::is_regular_file(path));
        return path;
    }

    fs::path ExportPath(const Kit& kit, const Json& record, const char* field)
    {
        return RelativePath(record[field].AsString(), "Assets/Models/" + std::string(kit.category) + "/Kit/");
    }

    const Json& Hero(const Json& manifest, std::string_view name)
    {
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& entry = manifest["assets"][i];
            if (entry["name"].AsString() == name)
            {
                return entry;
            }
        }
        throw std::runtime_error("Missing Wave 12 landmark " + std::string(name));
    }

    using Mesh = Spark::Graphics::Detail::OBJStaticMeshData;

    // Exercise the actual platform-neutral importer, including confinement and MTL resolution.
    Mesh Import(const Kit& kit, const Json& record)
    {
        Mesh mesh;
        std::string error;
        const auto obj = ExportPath(kit, record, "obj_path");
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(obj, mesh, error));
        ASSERT_FALSE(mesh.vertices.empty());
        ASSERT_TRUE(record["triangle_count"].AsInt() > 0);
        ASSERT_EQ(mesh.indices.size(), static_cast<size_t>(record["triangle_count"].AsInt()) * 3);
        for (const auto index : mesh.indices)
        {
            ASSERT_TRUE(index < mesh.vertices.size());
        }
        return mesh;
    }

    void Bounds(const Mesh& mesh, const Json& record)
    {
        ASSERT_EQ(record["bounds"]["min"].Size(), size_t{3});
        ASSERT_EQ(record["bounds"]["max"].Size(), size_t{3});
        auto lo = mesh.vertices.front().position;
        auto hi = lo;
        for (const auto& vertex : mesh.vertices)
        {
            for (size_t axis = 0; axis < 3; ++axis)
            {
                ASSERT_TRUE(std::isfinite(vertex.position[axis]));
                lo[axis] = (std::min)(lo[axis], vertex.position[axis]);
                hi[axis] = (std::max)(hi[axis], vertex.position[axis]);
            }
            const auto& n = vertex.normal;
            EXPECT_NEAR(n[0] * n[0] + n[1] * n[1] + n[2] * n[2], 1.0f, 0.0003f);
            EXPECT_TRUE(std::isfinite(vertex.texCoord[0]) && std::isfinite(vertex.texCoord[1]));
        }
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_NEAR(lo[axis], record["bounds"]["min"][axis].AsNumber(), 0.000002);
            EXPECT_NEAR(hi[axis], record["bounds"]["max"][axis].AsNumber(), 0.000002);
            EXPECT_TRUE(hi[axis] - lo[axis] > 0.5f && hi[axis] - lo[axis] < 30.0f);
        }
        EXPECT_NEAR(lo[1], 0.0f, 0.002f);
    }

    std::set<std::string> Palette(const Kit& kit, const Json& record, const Mesh& mesh)
    {
        std::set<std::string> names;
        std::set<std::string> colored;
        std::string current;
        std::istringstream stream(Read(ExportPath(kit, record, "mtl_path")));
        std::string line;
        while (std::getline(stream, line))
        {
            std::istringstream row(line);
            std::string key;
            row >> key;
            if (key == "newmtl")
            {
                ASSERT_TRUE(static_cast<bool>(row >> current));
                EXPECT_TRUE(current.starts_with(std::string(kit.category) + "_"));
                EXPECT_TRUE(names.insert(current).second);
            }
            else if (key == "Kd")
            {
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    double value = -1.0;
                    ASSERT_TRUE(static_cast<bool>(row >> value));
                    EXPECT_TRUE(std::isfinite(value) && value >= 0.0 && value <= 1.0);
                }
                colored.insert(current);
            }
        }
        EXPECT_TRUE(names == colored);
        std::set<int> used;
        size_t covered = 0;
        for (const auto& group : mesh.submeshes)
        {
            EXPECT_EQ(static_cast<size_t>(group.indexStart), covered);
            EXPECT_TRUE(group.indexCount > 0 && group.indexCount % 3 == 0);
            EXPECT_TRUE(group.materialId >= 0 && static_cast<size_t>(group.materialId) < names.size());
            used.insert(group.materialId);
            covered += group.indexCount;
        }
        EXPECT_EQ(covered, mesh.indices.size());
        EXPECT_EQ(used.size(), names.size());
        return names;
    }

    void Digest(const fs::path& path, const std::string& expected)
    {
        EXPECT_EQ(expected.size(), size_t{64});
        EXPECT_TRUE(std::all_of(expected.begin(), expected.end(),
                                [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }));
        std::string actual, error;
        ASSERT_TRUE(Spark::FileIntegrity::ComputeSha256(path, actual, error));
        if (actual != expected && path.extension() == ".py")
        {
            // Python files use text=auto. Provenance can therefore describe the other
            // platform's checkout line endings while all source content is unchanged.
            struct Temporary
            {
                fs::path directory = fs::temp_directory_path() /
                                     ("spark-wave12-digest-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
                Temporary() { ASSERT_TRUE(fs::create_directory(directory)); }
                ~Temporary()
                {
                    std::error_code ignored;
                    fs::remove(directory / "source.py", ignored);
                    fs::remove(directory, ignored);
                }
            } temporary;
            const auto normalizedPath = temporary.directory / "source.py";
            std::string lf;
            const auto original = Read(path);
            for (size_t i = 0; i < original.size(); ++i)
            {
                if (original[i] != '\r' || i + 1 == original.size() || original[i + 1] != '\n')
                {
                    lf += original[i];
                }
            }
            std::string crlf;
            for (const char c : lf)
            {
                if (c == '\n')
                {
                    crlf += '\r';
                }
                crlf += c;
            }
            for (const auto* text : {&lf, &crlf})
            {
                {
                    std::ofstream output(normalizedPath, std::ios::binary);
                    ASSERT_TRUE(output.is_open());
                    output.write(text->data(), static_cast<std::streamsize>(text->size()));
                    ASSERT_TRUE(output.good());
                }
                ASSERT_TRUE(Spark::FileIntegrity::ComputeSha256(normalizedPath, actual, error));
                if (actual == expected)
                {
                    break;
                }
            }
        }
        EXPECT_EQ(actual, expected);
    }

    void Geometry(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        const auto& record = Hero(manifest, kit.landmark);
        const auto mesh = Import(kit, record);
        EXPECT_TRUE(record["triangle_budget"].AsInt() > 0);
        EXPECT_TRUE(mesh.indices.size() / 3 <= static_cast<size_t>(record["triangle_budget"].AsInt()));
        Bounds(mesh, record);
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]].position;
            const auto& b = mesh.vertices[mesh.indices[i + 1]].position;
            const auto& c = mesh.vertices[mesh.indices[i + 2]].position;
            const std::array<double, 3> cross{(b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]),
                                              (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
                                              (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])};
            EXPECT_TRUE(cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2] > 1.0e-20);
        }
    }

    void Materials(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        const auto& record = Hero(manifest, kit.landmark);
        const auto& lod = record["variants"]["lod1"];
        const auto colors = Palette(kit, record, Import(kit, record));
        EXPECT_TRUE(colors.size() >= 5);
        EXPECT_TRUE(colors == Palette(kit, lod, Import(kit, lod)));
    }

    void Lod(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        const auto& source = Hero(manifest, kit.landmark);
        const auto& record = source["variants"]["lod1"];
        const auto path = ExportPath(kit, record, "obj_path");
        EXPECT_EQ(path.filename().string(), std::string(kit.landmark) + "_lod1.obj");
        const auto mesh = Import(kit, record);
        EXPECT_TRUE(static_cast<double>(mesh.indices.size() / 3) <= 0.40 * source["triangle_count"].AsNumber());
        EXPECT_TRUE(record["decimate_ratio"].AsNumber() > 0.0 && record["decimate_ratio"].AsNumber() <= 0.40);
        Bounds(mesh, record);
    }

    void Collision(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        const auto& record = Hero(manifest, kit.landmark)["variants"]["collision"];
        const auto path = ExportPath(kit, record, "obj_path");
        EXPECT_EQ(path.filename().string(), std::string(kit.landmark) + "_collision.obj");
        const auto mesh = Import(kit, record);
        EXPECT_TRUE(record["triangle_cap"].AsInt() > 0 && record["triangle_cap"].AsInt() <= 200);
        EXPECT_TRUE(mesh.indices.size() / 3 <= static_cast<size_t>(record["triangle_cap"].AsInt()));
        EXPECT_EQ(record["kind"].AsString(), std::string("hull"));
        Bounds(mesh, record);
        EXPECT_EQ(Palette(kit, record, mesh).size(), size_t{1});
    }

    void Provenance(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        EXPECT_EQ(manifest["schema_version"].AsInt(), 1);
        EXPECT_EQ(manifest["module"].AsString(), std::string(kit.module));
        EXPECT_EQ(manifest["blender_version"].AsString(), std::string("5.2.1 LTS"));
        EXPECT_TRUE(manifest["assets"].Size() >= kit.minimumAssets);
        std::set<std::string> names;
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            EXPECT_TRUE(names.insert(manifest["assets"][i]["name"].AsString()).second);
        }
        EXPECT_TRUE(names.contains(kit.landmark));
        EXPECT_EQ(manifest["author_script"]["path"].AsString(),
                  "tools/blender/author_" + std::string(kit.author) + "_kit.py");
        EXPECT_EQ(manifest["export_convention"].AsString(),
                  std::string("meters, ground pivot, Y-up, forward_axis=Z (left-handed +Z-forward)"));
        for (const char* key : {"author_script", "library", "blend", "license"})
        {
            Digest(RelativePath(manifest[key]["path"].AsString(), ""), manifest[key]["sha256"].AsString());
        }
        if (std::string_view(kit.category) != "Showcase")
        {
            Digest(RelativePath(manifest["author_support"]["path"].AsString(), "tools/blender/"),
                   manifest["author_support"]["sha256"].AsString());
        }
        const auto& source = Hero(manifest, kit.landmark);
        const auto modulePath = Root() / "GameModules" / kit.module / "asset-references.json";
        Json module;
        std::string error;
        ASSERT_TRUE(Spark::Json::ParseStrict(Read(modulePath), &module, &error));
        const auto& references = module["references"];
        ASSERT_TRUE(references.IsArray());
        size_t matched = 0;
        for (size_t i = 0; i < references.Size(); ++i)
        {
            const auto& entry = references[i];
            if (entry["path"].AsString() == source["obj_path"].AsString())
            {
                ++matched;
                EXPECT_EQ(entry["sha256"].AsString(), source["obj_sha256"].AsString());
                EXPECT_EQ(entry["provenanceRule"].AsString(), std::string(kit.author) + "-blender-kit");
            }
        }
        EXPECT_EQ(matched, size_t{1});
        for (const Json* record : {&source, &source["variants"]["lod1"], &source["variants"]["collision"]})
        {
            Digest(ExportPath(kit, *record, "obj_path"), (*record)["obj_sha256"].AsString());
            Digest(ExportPath(kit, *record, "mtl_path"), (*record)["mtl_sha256"].AsString());
        }
    }

    void CheckHeaderBoundary(const Kit& kit)
    {
        const auto directory = Root() / "GameModules" / kit.module / "Source";
        for (const auto& entry : fs::recursive_directory_iterator(directory))
        {
            if (!entry.is_regular_file() || (entry.path().extension() != ".h" && entry.path().extension() != ".cpp"))
            {
                continue;
            }
            const auto source = Read(entry.path());
            std::istringstream lines(source);
            std::string line;
            while (std::getline(lines, line))
            {
                if (line.find("include") != std::string::npos && line.find('#') != std::string::npos)
                {
                    std::replace(line.begin(), line.end(), '\\', '/');
                    EXPECT_TRUE(line.find("SparkEngine/Source") == std::string::npos);
                    EXPECT_TRUE(line.find("ThirdParty/") == std::string::npos);
                    EXPECT_TRUE(line.find("Engine/ECS/") == std::string::npos);
                    EXPECT_TRUE(line.find("Core/EngineContext.h") == std::string::npos);
                }
            }
        }
    }

    class Context final : public Spark::IEngineContext
    {
      public:
        explicit Context(::World& value) : world(&value) {}
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        ::AudioEngine* GetAudio() override { return nullptr; }
        const ::AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        ::World* GetWorld() override { return world; }
        const ::World* GetWorld() const override { return world; }
        bool IsHeadless() const override { return headless; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }
        ::World* world;
        bool headless = false;
    };

    EntityID HostCamera(::World& world)
    {
        const EntityID entity = world.CreateEntity("Wave12ForeignHost");
        world.AddComponent<Transform>(entity, Transform{{11, 22, 33}, {}, {1, 1, 1}});
        world.AddComponent<Camera>(entity, Camera{73.0f, 0.1f, 5000.0f, true});
        return entity;
    }

    uint32_t FindLandmark(const World& world, const Kit& kit)
    {
        uint32_t found = UINT32_MAX;
        for (const uint32_t id : Spark::NativeDiagnostics::WorldGetMeshEntities(world))
        {
            if (fs::path(Spark::NativeDiagnostics::WorldGetMeshPath(world, id)).stem().string() == kit.landmark)
            {
                EXPECT_EQ(found, UINT32_MAX);
                found = id;
            }
        }
        EXPECT_TRUE(found != UINT32_MAX);
        return found;
    }

    // Called on the test thread. The caller owns the world and its production builder.
    // Inspect the mesh actually attached by the builder, then require its cleanup to preserve the host camera.
    void CheckLivePlacement(const World& world, const Kit& kit)
    {
        const auto landmark = FindLandmark(world, kit);
        ASSERT_NE(landmark, UINT32_MAX);
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsMeshVisible(world, landmark));
        const auto path = Spark::NativeDiagnostics::WorldGetMeshPath(world, landmark);
        const auto expected = "Assets/Models/" + std::string(kit.category) + "/Kit/" + kit.landmark + ".obj";
        ASSERT_EQ(path, expected);
        Mesh mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(Root() / path, mesh, error));
        EXPECT_FALSE(mesh.vertices.empty());
    }

    void Staging(const Kit& kit)
    {
        static_assert(SPARK_SDK_VERSION == 17);
        CheckHeaderBoundary(kit);
        const std::string_view category(kit.category);
        World world;
        Context context(world);
        const auto host = HostCamera(world);
        if (category == "FPS")
        {
            EngineContext engine;
            engine.SetWorld(&world);
            auto* scene = engine.GetTemplateSceneService();
            ASSERT_TRUE(scene != nullptr);
            const auto session = scene->OpenLiveWorldSession("Wave12FpsTrainingKit");
            ASSERT_NE(session, Spark::InvalidTemplateSceneSession);
            size_t placed = 0;
            SparkFPS::ForEachTrainingKitPlacement(
                [&](const SparkFPS::KitPlacement& placement)
                {
                    const auto path = (fs::path("Assets") / placement.model).generic_string();
                    const Spark::TemplateTransform transform{placement.position.x,
                                                             placement.position.y,
                                                             placement.position.z,
                                                             0.0f,
                                                             placement.yaw * 180.0f / DirectX::XM_PI,
                                                             0.0f,
                                                             1.0f,
                                                             1.0f,
                                                             1.0f};
                    const auto entity = scene->CreateMeshProp(session, placement.name, path, transform);
                    ASSERT_NE(entity, Spark::InvalidTemplateEntity);
                    ++placed;
                });
            EXPECT_EQ(placed, std::size(SparkFPS::TrainingKitPlacements));
            EXPECT_EQ(scene->GetOwnedEntityCount(session), placed);
            CheckLivePlacement(world, kit);
            scene->CloseSession(session);
            EXPECT_EQ(scene->GetOwnedEntityCount(session), size_t{0});
            engine.SetWorld(nullptr);
        }
        else if (category == "Showcase")
        {
            GameplayShowcase gallery;
            ASSERT_TRUE(gallery.Initialize(&context));
            CheckLivePlacement(world, kit);
            gallery.Shutdown();
        }
        else if (category == "MMOFPS")
        {
            Terrafront::TFOutpostShowcase outpost;
            outpost.Sync(&context, true);
            ASSERT_TRUE(outpost.IsBuilt());
            CheckLivePlacement(world, kit);
            outpost.Clear();
        }
#ifdef SPARK_TEST_HAS_IMGUI
        else if (category == "RTS")
        {
            EngineContext engine;
            engine.SetWorld(&world);
            RTS::RTSUnitSystem units;
            RTS::RTSBuildingSystem buildings;
            RTS::RTSResourceSystem resources;
            RTS::RTSCommandSystem commands;
            RTS::RTSFogOfWarSystem fog;
            RTS::RTSMatchSystem match;
            RTS::RTSSkirmishSimulation simulation;
            RTS::RTSDemoPresentation demo;
            ASSERT_TRUE(simulation.Initialize(&engine, {&units, &buildings, &resources, &commands, &fog, &match}));
            ASSERT_TRUE(demo.Initialize(&engine, &units, &buildings, &resources, &commands, &fog, &match, &simulation));
            CheckLivePlacement(world, kit);
            demo.Shutdown();
            engine.SetWorld(nullptr);
        }
        else if (category == "Racing")
        {
            Racing::RacingTrackSystem track;
            ASSERT_TRUE(track.Initialize(&context));
            CheckLivePlacement(world, kit);
            track.Shutdown();
        }
        else if (category == "Platformer")
        {
            EngineContext engine;
            engine.SetWorld(&world);
            Platformer::PlatformerLevelSystem level;
            Platformer::PlatformerCheckpointSystem checkpoints;
            Platformer::PlatformerPlayerController player;
            Platformer::PlatformerCollectibleSystem collectibles;
            Platformer::PlatformerHazardSystem hazards;
            ASSERT_TRUE(level.Initialize(&engine));
            ASSERT_TRUE(checkpoints.Initialize(&engine));
            ASSERT_TRUE(player.Initialize(&engine, &checkpoints, &level));
            ASSERT_TRUE(collectibles.Initialize(nullptr));
            ASSERT_TRUE(hazards.Initialize(nullptr));
            {
                Platformer::PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
                ASSERT_TRUE(flow.StartLevel(0));
                CheckLivePlacement(world, kit);
            }
            hazards.Shutdown();
            collectibles.Shutdown();
            player.Shutdown();
            checkpoints.Shutdown();
            level.Shutdown();
            engine.SetWorld(nullptr);
        }
#endif
#ifdef SPARK_ANGELSCRIPT_SUPPORT
        else if (category == "VisualScript")
        {
            AngelScriptEngine engine;
            ASSERT_TRUE(engine.Initialize());
            {
                Spark::VisualScriptDemo::DemoWorld demo(world, engine, &context);
                const std::array roots{Root() / "GameModules/SparkGameVisualScript/Assets/Scripts/Generated"};
                ASSERT_TRUE(demo.LoadScripts(roots));
                ASSERT_TRUE(demo.Spawn());
                CheckLivePlacement(world, kit);
                demo.DestroyEntities();
            }
            engine.Shutdown();
        }
#endif
        else
        {
#ifndef SPARK_TEST_HAS_IMGUI
            if (category == "RTS" || category == "Racing" || category == "Platformer")
            {
                SKIP_TEST("Production landmark fixture requires ImGui support");
            }
#endif
#ifndef SPARK_ANGELSCRIPT_SUPPORT
            if (category == "VisualScript")
            {
                SKIP_TEST("Production landmark fixture requires AngelScript support");
            }
#endif
            // A new category must exercise production placement before it can pass.
            ASSERT_TRUE(false);
        }
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(world, static_cast<uint32_t>(host)));
        EXPECT_EQ(world.GetEntityCount(), size_t{1});
    }

} // namespace Wave12Action

TEST(Wave12BlenderAction_ShowcaseSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_ShowcaseMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_ShowcaseLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_ShowcaseCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_ShowcaseManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_ShowcasePublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[0]);
}

TEST(Wave12BlenderAction_FPSSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_FPSMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_FPSLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_FPSCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_FPSManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_FPSPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[1]);
}

TEST(Wave12BlenderAction_MMOFPSSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_MMOFPSMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_MMOFPSLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_MMOFPSCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_MMOFPSManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_MMOFPSPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[2]);
}

TEST(Wave12BlenderAction_RTSSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RTSMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RTSLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RTSCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RTSManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RTSPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[3]);
}

TEST(Wave12BlenderAction_RacingSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_RacingMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_RacingLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_RacingCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_RacingManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_RacingPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[4]);
}

TEST(Wave12BlenderAction_PlatformerSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_PlatformerMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_PlatformerLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_PlatformerCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_PlatformerManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_PlatformerPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[5]);
}

TEST(Wave12BlenderAction_VisualScriptSourceGeometry)
{
    Wave12Action::Geometry(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_VisualScriptMaterialLibrary)
{
    Wave12Action::Materials(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_VisualScriptLodReduction)
{
    Wave12Action::Lod(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_VisualScriptCollisionProxy)
{
    Wave12Action::Collision(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_VisualScriptManifestProvenance)
{
    Wave12Action::Provenance(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_VisualScriptPublicSdkStaging)
{
    Wave12Action::Staging(Wave12Action::Kits[6]);
}

TEST(Wave12BlenderAction_GalleryStageTelemetryTracksLiveOwnership)
{
    World world;
    Wave12Action::Context context(world);
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[0]);
    const auto before = gallery.GetOutcome();
    EXPECT_TRUE(before.worldAttached && before.stageCameraOwned);
    EXPECT_TRUE(before.stageAlive > 0 && before.stageAlive == before.stageTracked);
    Spark::NativeDiagnostics::WorldDestroyEntity(world, landmark);
    const auto after = gallery.GetOutcome();
    EXPECT_EQ(after.stageTracked, before.stageTracked);
    EXPECT_EQ(after.stageAlive + uint32_t{1}, before.stageAlive);
    gallery.Shutdown();
    const auto closed = gallery.GetOutcome();
    EXPECT_FALSE(closed.worldAttached || closed.stageCameraOwned);
    EXPECT_EQ(closed.stageTracked, uint32_t{0});
    EXPECT_EQ(closed.stageAlive, uint32_t{0});
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_GalleryHostCameraHandoffUpdatesTelemetry)
{
    World world;
    Wave12Action::Context context(world);
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    ASSERT_TRUE(gallery.GetOutcome().stageCameraOwned);
    const auto host = Wave12Action::HostCamera(world);
    gallery.Update(0.016f);
    EXPECT_FALSE(gallery.GetOutcome().stageCameraOwned);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    world.DestroyEntity(host);
    gallery.Update(0.016f);
    EXPECT_TRUE(gallery.GetOutcome().stageCameraOwned);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    gallery.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_GalleryResolutionTracksMeshLossWithoutLosingOwnership)
{
    World world;
    Wave12Action::Context context(world);
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[0]);
    // Use an absolute asset path so the assertion is independent of CTest's working directory.
    const auto obj = (Wave12Action::Root() / "Assets/Models/Showcase/Kit/showcase_foucault_pendulum.obj").u8string();
    const std::string_view path(reinterpret_cast<const char*>(obj.data()), obj.size());
    Spark::NativeDiagnostics::WorldSetMesh(world, landmark, path);
    const auto mounted = gallery.GetOutcome();
    ASSERT_TRUE(mounted.stageResolved > 0);
    Spark::NativeDiagnostics::WorldRemoveMesh(world, landmark);
    const auto removed = gallery.GetOutcome();
    EXPECT_EQ(removed.stageAlive, mounted.stageAlive);
    EXPECT_EQ(removed.stageResolved + uint32_t{1}, mounted.stageResolved);
    EXPECT_STR_CONTAINS(gallery.GetStatus(), GameplayShowcase::FormatStageOutcome(removed));
    gallery.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_GalleryHeadlessReportsActorsWithoutStageOrCamera)
{
    World world;
    Wave12Action::Context context(world);
    context.headless = true;
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    gallery.Update(0.016f);
    const auto outcome = gallery.GetOutcome();
    EXPECT_TRUE(outcome.worldAttached && outcome.spawnedCount > 0);
    EXPECT_FALSE(outcome.stageCameraOwned);
    EXPECT_EQ(outcome.stageTracked, uint32_t{0});
    EXPECT_EQ(outcome.stageAlive, uint32_t{0});
    EXPECT_EQ(outcome.stageResolved, uint32_t{0});
    gallery.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_GalleryTelemetryRejectsReplacementWorld)
{
    World first, second;
    Wave12Action::Context context(first);
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    const auto foreign = Spark::NativeDiagnostics::WorldCreateEntity(second, "ReplacementHost");
    context.world = &second;
    const auto outcome = gallery.GetOutcome();
    EXPECT_FALSE(outcome.worldAttached || outcome.stageCameraOwned);
    EXPECT_TRUE(outcome.stageTracked > 0);
    EXPECT_EQ(outcome.stageAlive, uint32_t{0});
    EXPECT_EQ(outcome.stageResolved, uint32_t{0});
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(second, foreign));
    context.world = &first;
    gallery.Shutdown();
    EXPECT_EQ(first.GetEntityCount(), size_t{0});
    EXPECT_EQ(second.GetEntityCount(), size_t{1});
}

TEST(Wave12BlenderAction_GalleryShutdownPreservesTransferredProp)
{
    World world;
    Wave12Action::Context context(world);
    GameplayShowcase gallery;
    ASSERT_TRUE(gallery.Initialize(&context));
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[0]);
    const auto before = gallery.GetOutcome();
    auto foreignAlive = std::make_shared<bool>(true);
    const auto foreignToken = Spark::NativeDiagnostics::WorldCreateLifetimeToken(foreignAlive);
    Spark::NativeDiagnostics::WorldAttachOwnerProbe(world, landmark, UINT64_MAX, foreignToken);
    EXPECT_EQ(gallery.GetOutcome().stageAlive + uint32_t{1}, before.stageAlive);
    gallery.Shutdown();
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsOwnedByNonce(world, landmark, UINT64_MAX));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    Spark::NativeDiagnostics::WorldDestroyEntity(world, landmark);
}

TEST(Wave12BlenderAction_GalleryStageOutcomeFormatIsStable)
{
    ShowcaseOutcome outcome;
    EXPECT_EQ(GameplayShowcase::FormatStageOutcome(outcome),
              std::string("SPARK_SHOWCASE_STAGE world=0 tracked=0 live=0 meshes=0 camera=0"));
    outcome.worldAttached = true;
    outcome.stageTracked = 12;
    outcome.stageAlive = 10;
    outcome.stageResolved = 9;
    outcome.stageCameraOwned = true;
    EXPECT_EQ(GameplayShowcase::FormatStageOutcome(outcome),
              std::string("SPARK_SHOWCASE_STAGE world=1 tracked=12 live=10 meshes=9 camera=1"));
    EXPECT_TRUE(GameplayShowcase::FormatOutcome(outcome).find("SPARK_SHOWCASE_OUTCOME ") == 0);
}

TEST(Wave12BlenderAction_TerrafrontLiveTelemetryDetectsRemovedLandmark)
{
    World world;
    Wave12Action::Context context(world);
    Terrafront::TFOutpostShowcase outpost;
    EXPECT_EQ(outpost.OwnedEntityCount(), size_t{0});
    outpost.Sync(&context, true);
    ASSERT_TRUE(outpost.IsBuilt());
    const auto tracked = outpost.EntityCount();
    EXPECT_EQ(outpost.OwnedEntityCount(), tracked);
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[2]);
    Spark::NativeDiagnostics::WorldDestroyEntity(world, landmark);
    EXPECT_EQ(outpost.EntityCount(), tracked);
    EXPECT_EQ(outpost.OwnedEntityCount() + size_t{1}, tracked);
    outpost.Clear();
    EXPECT_EQ(outpost.OwnedEntityCount(), size_t{0});
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_TerrafrontLiveTelemetryRejectsTransferredLandmark)
{
    World world;
    Wave12Action::Context context(world);
    Terrafront::TFOutpostShowcase outpost;
    outpost.Sync(&context, true);
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[2]);
    const auto tracked = outpost.OwnedEntityCount();
    auto foreignAlive = std::make_shared<bool>(true);
    const auto token = Spark::NativeDiagnostics::WorldCreateLifetimeToken(foreignAlive);
    Spark::NativeDiagnostics::WorldAttachOwnerProbe(world, landmark, UINT64_MAX, token);
    EXPECT_EQ(outpost.OwnedEntityCount() + size_t{1}, tracked);
    outpost.Clear();
    EXPECT_EQ(outpost.OwnedEntityCount(), size_t{0});
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsOwnedByNonce(world, landmark, UINT64_MAX));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    Spark::NativeDiagnostics::WorldDestroyEntity(world, landmark);
}

TEST(Wave12BlenderAction_TerrafrontTelemetrySurvivesDestroyedWorld)
{
    auto world = std::make_unique<World>();
    Wave12Action::Context context(*world);
    Terrafront::TFOutpostShowcase outpost;
    outpost.Sync(&context, true);
    EXPECT_TRUE(outpost.OwnedEntityCount() > 0);
    world.reset();
    context.world = nullptr;
    EXPECT_EQ(outpost.OwnedEntityCount(), size_t{0});
    outpost.Clear();
    outpost.Clear();
    EXPECT_EQ(outpost.EntityCount(), size_t{0});
}

TEST(Wave12BlenderAction_TerrafrontTelemetrySurvivesWorldReplacement)
{
    World first, second;
    Wave12Action::Context context(first);
    const auto sentinel = Spark::NativeDiagnostics::WorldCreateEntity(first, "ForeignResident");
    Terrafront::TFOutpostShowcase outpost;
    outpost.Sync(&context, true);
    const auto original = outpost.OwnedEntityCount();
    context.world = &second;
    outpost.Sync(&context, true);
    EXPECT_EQ(outpost.OwnedEntityCount(), original);
    EXPECT_EQ(first.GetEntityCount(), size_t{1});
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(first, sentinel));
    EXPECT_TRUE(Wave12Action::FindLandmark(second, Wave12Action::Kits[2]) != UINT32_MAX);
    outpost.Clear();
    EXPECT_EQ(second.GetEntityCount(), size_t{0});
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave12BlenderAction_RtsLiveMeshTelemetryExcludesRemovedMesh)
{
    World world;
    EngineContext context;
    context.SetWorld(&world);
    RTS::RTSUnitSystem units;
    RTS::RTSBuildingSystem buildings;
    RTS::RTSResourceSystem resources;
    RTS::RTSCommandSystem commands;
    RTS::RTSFogOfWarSystem fog;
    RTS::RTSMatchSystem match;
    RTS::RTSSkirmishSimulation simulation;
    RTS::RTSDemoPresentation demo;
    const auto host = Wave12Action::HostCamera(world);
    EXPECT_EQ(demo.GetLiveKitPropCount(), size_t{0});
    ASSERT_TRUE(simulation.Initialize(&context, {&units, &buildings, &resources, &commands, &fog, &match}));
    ASSERT_TRUE(demo.Initialize(&context, &units, &buildings, &resources, &commands, &fog, &match, &simulation));
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[3]);
    const auto before = demo.GetLiveKitPropCount();
    EXPECT_TRUE(before > 0);
    Spark::NativeDiagnostics::WorldRemoveMesh(world, landmark);
    EXPECT_EQ(demo.GetLiveKitPropCount() + size_t{1}, before);
    demo.Shutdown();
    EXPECT_EQ(demo.GetLiveKitPropCount(), size_t{0});
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
}

TEST(Wave12BlenderAction_RacingLiveMeshTelemetryExcludesRemovedMesh)
{
    World world;
    Wave12Action::Context context(world);
    const auto host = Wave12Action::HostCamera(world);
    Racing::RacingTrackSystem track;
    EXPECT_EQ(track.GetLiveKitPropCount(), size_t{0});
    ASSERT_TRUE(track.Initialize(&context));
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[4]);
    const auto before = track.GetLiveKitPropCount();
    EXPECT_TRUE(before > 0);
    Spark::NativeDiagnostics::WorldRemoveMesh(world, landmark);
    EXPECT_EQ(track.GetLiveKitPropCount() + size_t{1}, before);
    track.Shutdown();
    EXPECT_EQ(track.GetLiveKitPropCount(), size_t{0});
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
}

TEST(Wave12BlenderAction_PlatformerLiveMeshTelemetryExcludesRemovedMesh)
{
    World world;
    EngineContext context;
    context.SetWorld(&world);
    Platformer::PlatformerLevelSystem level;
    Platformer::PlatformerCheckpointSystem checkpoints;
    Platformer::PlatformerPlayerController player;
    Platformer::PlatformerCollectibleSystem collectibles;
    Platformer::PlatformerHazardSystem hazards;
    ASSERT_TRUE(level.Initialize(&context));
    ASSERT_TRUE(checkpoints.Initialize(&context));
    ASSERT_TRUE(player.Initialize(&context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));
    const auto host = Wave12Action::HostCamera(world);
    {
        Platformer::PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        EXPECT_EQ(flow.GetLiveKitPropCount(), size_t{0});
        ASSERT_TRUE(flow.StartLevel(0));
        const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[5]);
        const auto before = flow.GetLiveKitPropCount();
        EXPECT_TRUE(before > 0);
        Spark::NativeDiagnostics::WorldRemoveMesh(world, landmark);
        EXPECT_EQ(flow.GetLiveKitPropCount() + size_t{1}, before);
    }
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}
#endif

#ifdef SPARK_ANGELSCRIPT_SUPPORT
TEST(Wave12BlenderAction_VisualScriptLiveMeshTelemetryExcludesRemovedMesh)
{
    World world;
    Wave12Action::Context context(world);
    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());
    const auto host = Wave12Action::HostCamera(world);
    Spark::VisualScriptDemo::DemoWorld demo(world, engine, &context);
    EXPECT_EQ(demo.GetLiveKitPropCount(), size_t{0});
    const std::array roots{Wave12Action::Root() / "GameModules/SparkGameVisualScript/Assets/Scripts/Generated"};
    ASSERT_TRUE(demo.LoadScripts(roots));
    ASSERT_TRUE(demo.Spawn());
    const auto landmark = Wave12Action::FindLandmark(world, Wave12Action::Kits[6]);
    const auto before = demo.GetLiveKitPropCount();
    EXPECT_TRUE(before > 0);
    Spark::NativeDiagnostics::WorldRemoveMesh(world, landmark);
    EXPECT_EQ(demo.GetLiveKitPropCount() + size_t{1}, before);
    demo.DestroyEntities();
    EXPECT_EQ(demo.GetLiveKitPropCount(), size_t{0});
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    engine.Shutdown();
}
#endif


TEST(Wave12BlenderAction_ProductionModulesAdvertiseSdk17)
{
#ifdef SPARK_TEST_HAS_GAME_MODULES
    for (const auto& kit : Wave12Action::Kits)
    {
#ifdef _WIN32
        const auto filename = std::string(kit.module) + ".dll";
#elif defined(__APPLE__)
        const auto filename = "lib" + std::string(kit.module) + ".dylib";
#else
        const auto filename = "lib" + std::string(kit.module) + ".so";
#endif
        const auto path = Wave12Action::fs::path(u8"" SPARK_TEST_SPARK_GAME_MODULE_PATH).parent_path() / filename;
        ASSERT_TRUE(Wave12Action::fs::is_regular_file(path));
        const auto utf8 = path.generic_u8string();
        ModuleManager manager;
        {
            // Staging an instrumented module can exceed the sanitizer wrapper's 16 MiB file limit.
            const SparkTestFixtures::ScopedUnboundedFileSize fileSizeLimit;
            ASSERT_TRUE(manager.LoadModule(std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size())));
        }
        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), size_t{1});
        const auto* module = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(module != nullptr);
        EXPECT_EQ(module->GetModuleInfo().sdkVersion, SPARK_SDK_VERSION);
        manager.UnloadAll();
        EXPECT_EQ(manager.GetModuleCount(), size_t{0});
    }
#else
    SKIP_TEST("Production module metadata requires the complete game-module catalog");
#endif
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    // Render without a host Begin(). An implicit ImGui window must remain unused.
    struct HudFrames
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        HudFrames()
        {
            ImGui::SetCurrentContext(context);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.DisplaySize = ImVec2(640.0f, 420.0f);
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            unsigned char* pixels = nullptr;
            int width = 0;
            int height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        }

        ~HudFrames()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
        HudFrames(const HudFrames&) = delete;
        HudFrames& operator=(const HudFrames&) = delete;

        template <typename Draw> void Run(Draw draw)
        {
            ImGui::NewFrame();
            draw();
            ImGui::EndFrame();
            const auto* fallback = ImGui::FindWindowByName("Debug##Default");
            EXPECT_TRUE(fallback && !fallback->Active);
        }
    };
} // namespace

TEST(Wave13UI_MmoLocalDemoConsumesTheLoginFrame)
{
    Spark::Ui::Sdk::SparkUiRuntimeBlock runtime{};
    runtime.size = sizeof(runtime);
    runtime.scale = 2.0f;
    HudFrames frames;
    ImGui::GetIO().UserData = &runtime;
    MMO::MMOLoginUI login;
    bool consumed = false;
    const auto draw = [&] { consumed = login.RenderPreWorldFrame(); };
    frames.Run(draw);
    frames.Run(draw);
    ASSERT_TRUE(consumed);
    auto* panel = ImGui::FindWindowByName("Spark MMO - Login");
    ASSERT_TRUE(panel && panel->Active);
    EXPECT_GT(panel->Size.x, 400.0f);
    EXPECT_LE(panel->Size.x, ImGui::GetIO().DisplaySize.x);
    EXPECT_LE(panel->Size.y, ImGui::GetIO().DisplaySize.y);
    ImGui::ActivateItemByID(panel->GetID("Quick Enter Demo World"));
    frames.Run(draw);
    EXPECT_TRUE(consumed);
    EXPECT_TRUE(login.GetState() == MMO::LoginUIState::InGame);
    frames.Run(draw);
    EXPECT_FALSE(consumed);
    EXPECT_FALSE(panel->Active);
    login.SetState(MMO::LoginUIState::EnteringWorld);
    frames.Run(draw);
    EXPECT_TRUE(consumed);
    EXPECT_FALSE(panel->Active);
    login.SetState(MMO::LoginUIState::Login);
    frames.Run(draw);
    EXPECT_TRUE(consumed);
    EXPECT_TRUE(panel->Active);
}

TEST(Wave13UI_RacingDiagnosticsAreOptInAndDrawInsideTheCockpit)
{
    HudFrames frames;
    ::World world;
    Wave12Action::Context context(world);
    Racing::RacingHUDSystem hud;
    ASSERT_TRUE(hud.Initialize(&context));
    int calls = 0;
    ImGuiWindow* owner = nullptr;
    const auto draw = [&]
    {
        hud.RenderWithDiagnostics(
            [&]
            {
                ++calls;
                owner = ImGui::GetCurrentWindow();
                ImGui::TextUnformatted("Telemetry");
            });
    };
    frames.Run(draw);
    auto* panel = ImGui::FindWindowByName("Racing Cockpit Telemetry HUD");
    ASSERT_TRUE(panel && panel->Active);
    EXPECT_LE(panel->Size.y, ImGui::GetIO().DisplaySize.y);
    EXPECT_EQ(calls, 0);
    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 1100.0f);
    ImGui::SetWindowSize(panel, ImVec2(460.0f, 950.0f));
    panel->StateStorage.SetInt(panel->GetID("Subsystem Diagnostics"), 1);
    frames.Run(draw);
    EXPECT_EQ(calls, 1);
    EXPECT_TRUE(owner == panel);
    panel->StateStorage.SetInt(panel->GetID("Subsystem Diagnostics"), 0);
    frames.Run(draw);
    EXPECT_EQ(calls, 1);
    hud.Shutdown();
}

TEST(Wave13UI_RtsCompactCommandDeckKeepsDiagnosticsInTheHud)
{
    HudFrames frames;
    ::World world;
    Wave12Action::Context context(world);
    RTS::RTSUnitSystem units;
    RTS::RTSBuildingSystem buildings;
    RTS::RTSResourceSystem resources;
    RTS::RTSCommandSystem commands;
    RTS::RTSFogOfWarSystem fog;
    RTS::RTSMatchSystem match;
    RTS::RTSSkirmishSimulation simulation;
    RTS::RTSDemoPresentation demo;
    ASSERT_TRUE(simulation.Initialize(&context, {&units, &buildings, &resources, &commands, &fog, &match}));
    ASSERT_TRUE(demo.Initialize(&context, &units, &buildings, &resources, &commands, &fog, &match, &simulation));
    const auto draw = [&] { demo.RenderUI(); };
    frames.Run(draw);
    frames.Run(draw);
    auto* panel = ImGui::FindWindowByName("RTS Tactical Command & Battlefield");
    ASSERT_TRUE(panel && panel->Active);
    const float closedHeight = panel->Size.y;
    const ImGuiID diagnostics = panel->GetID("Subsystem Diagnostics");
    ImGui::ActivateItemByID(diagnostics);
    frames.Run(draw);
    EXPECT_EQ(panel->StateStorage.GetInt(diagnostics), 1);
    ImGui::ActivateItemByID(panel->GetID("Tactical map & orders"));
    frames.Run(draw);
    frames.Run(draw);
    EXPECT_GT(panel->Size.y, closedHeight);
    EXPECT_LE(panel->Size.y, ImGui::GetIO().DisplaySize.y);
    EXPECT_LE(panel->Size.x, ImGui::GetIO().DisplaySize.x);
    demo.Shutdown();
    simulation.Shutdown();
}
#endif
