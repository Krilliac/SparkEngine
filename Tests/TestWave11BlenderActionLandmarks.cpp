// Wave 11 shipped landmark contracts and live TERRAFRONT ownership regressions.
#include "TestFramework.h"
#include "Core/FileIntegrity.h"
#include "Engine/ECS/Components.h"
#include <Spark/JsonUtils.h>
#include "../GameModules/SparkGame/Source/Core/ShowcaseFrame.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"
#include "../GameModules/SparkGame/Source/Core/GameplayShowcase.h"

// SparkTests links the three presentation implementations only in its ImGui configuration.
#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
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
#include "../GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#endif
#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include "Engine/Scripting/AngelScriptEngine.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Wave11Action
{
    namespace fs = std::filesystem;
    using Json = Spark::Json::Value;

    struct Kit
    {
        const char* module;
        const char* category;
        const char* author;
        std::vector<std::string> legacy;
        std::vector<std::string> heroes;
    };

    const std::array<Kit, 7> Kits{{
        {"SparkGame",
         "Showcase",
         "showcase",
         {"display_pedestal", "info_signpost", "supply_crate", "light_pylon", "solar_trophy", "gallery_frame"},
         {"showcase_orrery_monument", "showcase_lighting_arch_pavilion"}},
        {"SparkGameFPS",
         "FPS",
         "fps",
         {"cover_barrier", "ammo_crate", "spawn_pad", "target_dummy", "weapon_rack", "radar_terminal"},
         {"fps_tactical_command_bunker", "fps_armory_supply_gantry"}},
        {"SparkGameMMOFPS",
         "MMOFPS",
         "mmofps",
         {"supply_drop_pod", "deployable_barricade", "comms_relay", "vehicle_pad", "outpost_bunker", "defense_turret",
          "energy_barrier", "field_rover"},
         {"tf_phased_radar_array", "tf_dropship_landing_beacon_pad", "tf_twin_aa_turret_emplacement"}},
        {"SparkGameRTS",
         "RTS",
         "rts",
         {"command_center", "barracks", "rally_flag", "command_center_crimson", "barracks_crimson",
          "rally_flag_crimson", "resource_node", "unit_marker", "refinery", "defense_turret", "harvester",
          "unit_sentinel"},
         {"rts_orbital_uplink_citadel", "rts_heavy_war_factory", "rts_shield_dome_projector"}},
        {"SparkGameRacing",
         "Racing",
         "racing",
         {"barrier_segment", "traffic_cone", "checkpoint_arch", "start_gantry", "tyre_stack", "race_car", "grandstand"},
         {"racing_start_finish_timing_gantry", "racing_pit_lane_service_bay", "racing_aero_prototype_car"}},
        {"SparkGamePlatformer",
         "Platformer",
         "platformer",
         {"floating_platform", "coin", "spring_pad", "spike_hazard", "goal_flag", "gem", "checkpoint_beacon",
          "goal_arch"},
         {"platformer_clockwork_gear_bridge", "platformer_crystal_bell_tower", "platformer_spring_launcher_pad"}},
        {"SparkGameVisualScript",
         "VisualScript",
         "visualscript",
         {"lever", "sliding_door", "pressure_plate", "signal_lamp", "logic_gate", "energy_node"},
         {"vs_logic_gate_archway", "vs_state_machine_core_pedestal"}},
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
        throw std::runtime_error("Cannot locate the Wave 11 source checkout");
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
        throw std::runtime_error("Missing Wave 11 landmark " + std::string(name));
    }

    struct Mesh
    {
        std::vector<std::array<double, 3>> vertices;
        std::array<double, 3> minimum{INFINITY, INFINITY, INFINITY};
        std::array<double, 3> maximum{-INFINITY, -INFINITY, -INFINITY};
        std::map<std::string, std::vector<std::array<size_t, 3>>> faces;
        size_t triangles = 0;
        size_t uvCount = 0;
        size_t normalCount = 0;
        std::string library;
    };

    Mesh ReadMesh(const fs::path& path)
    {
        Mesh mesh;
        std::ifstream stream(path);
        ASSERT_TRUE(stream.is_open());
        std::string material;
        std::string line;
        while (std::getline(stream, line))
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "v" || kind == "vn" || kind == "vt")
            {
                std::array<double, 3> point{};
                for (size_t axis = 0; axis < (kind == "vt" ? size_t{2} : size_t{3}); ++axis)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> point[axis]));
                    ASSERT_TRUE(std::isfinite(point[axis]));
                }
                if (kind == "v")
                {
                    mesh.vertices.push_back(point);
                    for (size_t axis = 0; axis < 3; ++axis)
                    {
                        mesh.minimum[axis] = (std::min)(mesh.minimum[axis], point[axis]);
                        mesh.maximum[axis] = (std::max)(mesh.maximum[axis], point[axis]);
                    }
                }
                else if (kind == "vn")
                {
                    EXPECT_NEAR(point[0] * point[0] + point[1] * point[1] + point[2] * point[2], 1.0, 0.0003);
                    ++mesh.normalCount;
                }
                else
                {
                    ++mesh.uvCount;
                }
            }
            else if (kind == "mtllib")
            {
                ASSERT_TRUE(mesh.library.empty());
                row >> mesh.library;
            }
            else if (kind == "usemtl")
            {
                row >> material;
                ASSERT_FALSE(material.empty());
            }
            else if (kind == "f")
            {
                ASSERT_FALSE(material.empty());
                std::array<size_t, 3> triangle{};
                for (size_t corner = 0; corner < triangle.size(); ++corner)
                {
                    std::string token;
                    ASSERT_TRUE(static_cast<bool>(row >> token));
                    std::replace(token.begin(), token.end(), '/', ' ');
                    std::istringstream indices(token);
                    size_t vertex = 0, uv = 0, normal = 0;
                    ASSERT_TRUE(static_cast<bool>(indices >> vertex >> uv >> normal));
                    ASSERT_TRUE(vertex > 0 && vertex <= mesh.vertices.size());
                    ASSERT_TRUE(uv > 0 && uv <= mesh.uvCount);
                    ASSERT_TRUE(normal > 0 && normal <= mesh.normalCount);
                    triangle[corner] = vertex - 1;
                }
                std::string excess;
                ASSERT_FALSE(static_cast<bool>(row >> excess));
                EXPECT_TRUE(triangle[0] != triangle[1] && triangle[1] != triangle[2] && triangle[2] != triangle[0]);
                mesh.faces[material].push_back(triangle);
                ++mesh.triangles;
            }
        }
        ASSERT_TRUE(!mesh.vertices.empty() && mesh.triangles > 0 && mesh.normalCount > 0 && mesh.uvCount > 0);
        EXPECT_EQ(mesh.library, path.stem().string() + ".mtl");
        return mesh;
    }

    void Bounds(const Mesh& mesh, const Json& record, bool grounded)
    {
        ASSERT_EQ(record["bounds"]["min"].Size(), size_t{3});
        ASSERT_EQ(record["bounds"]["max"].Size(), size_t{3});
        for (size_t axis = 0; axis < 3; ++axis)
        {
            const double lo = record["bounds"]["min"][axis].AsNumber();
            const double hi = record["bounds"]["max"][axis].AsNumber();
            EXPECT_TRUE(std::isfinite(lo) && std::isfinite(hi) && hi > lo);
            EXPECT_NEAR(mesh.minimum[axis], lo, 0.000002);
            EXPECT_NEAR(mesh.maximum[axis], hi, 0.000002);
        }
        if (grounded)
        {
            EXPECT_NEAR(mesh.minimum[1], 0.0, 0.002);
        }
    }

    void Material(const fs::path& path, const Mesh& mesh)
    {
        std::set<std::string> defined, colored;
        std::string current;
        std::istringstream stream(Read(path));
        std::string line;
        while (std::getline(stream, line))
        {
            std::istringstream row(line);
            std::string key;
            row >> key;
            if (key == "newmtl")
            {
                row >> current;
                EXPECT_TRUE(defined.insert(current).second);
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
        for (const auto& [name, faces] : mesh.faces)
        {
            EXPECT_TRUE(defined.contains(name) && colored.contains(name));
            EXPECT_FALSE(faces.empty());
        }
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
                                     ("spark-wave11-digest-" +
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

    void CheckManifest(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        EXPECT_EQ(manifest["schema_version"].AsInt(), 1);
        EXPECT_EQ(manifest["module"].AsString(), std::string(kit.module));
        EXPECT_EQ(manifest["blender_version"].AsString(), std::string("5.2.1 LTS"));
        EXPECT_EQ(manifest["author_script"]["path"].AsString(),
                  "tools/blender/author_" + std::string(kit.author) + "_kit.py");
        EXPECT_EQ(manifest["library"]["path"].AsString(), std::string("tools/blender/spark_kit.py"));
        const auto blend =
            RelativePath(manifest["blend"]["path"].AsString(), "Art/Blender/" + std::string(kit.module) + "/");
        EXPECT_TRUE(fs::file_size(blend) > 1024);
        EXPECT_EQ(manifest["license"]["name"].AsString(), std::string("Spark Open License 1.0"));
        std::set<std::string> names;
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& entry = manifest["assets"][i];
            const auto name = entry["name"].AsString();
            EXPECT_TRUE(names.insert(name).second);
            EXPECT_EQ(ExportPath(kit, entry, "obj_path").filename().string(), name + ".obj");
            EXPECT_EQ(ExportPath(kit, entry, "mtl_path").filename().string(), name + ".mtl");
        }
        for (const auto& name : kit.legacy)
        {
            EXPECT_TRUE(names.contains(name));
        }
        for (const auto& name : kit.heroes)
        {
            EXPECT_TRUE(names.contains(name));
        }
    }

    void CheckDigests(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (const char* key : {"author_script", "library", "blend", "license"})
        {
            Digest(RelativePath(manifest[key]["path"].AsString(), ""), manifest[key]["sha256"].AsString());
        }
        if (std::string_view(kit.category) != "Showcase")
        {
            EXPECT_EQ(manifest["author_support"]["path"].AsString(),
                      std::string("tools/blender/author_showcase_kit.py"));
            Digest(RelativePath(manifest["author_support"]["path"].AsString(), "tools/blender/"),
                   manifest["author_support"]["sha256"].AsString());
        }
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& entry = manifest["assets"][i];
            for (const Json* record : {&entry, &entry["variants"]["lod1"], &entry["variants"]["collision"]})
            {
                Digest(ExportPath(kit, *record, "obj_path"), (*record)["obj_sha256"].AsString());
                Digest(ExportPath(kit, *record, "mtl_path"), (*record)["mtl_sha256"].AsString());
            }
        }
    }

    void CheckHeroGeometry(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (const auto& name : kit.heroes)
        {
            const auto& entry = Hero(manifest, name);
            const auto mesh = ReadMesh(ExportPath(kit, entry, "obj_path"));
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(entry["triangle_count"].AsInt()));
            EXPECT_TRUE(mesh.triangles <= static_cast<size_t>(entry["triangle_budget"].AsInt()));
            EXPECT_TRUE(mesh.faces.size() >= 2);
            Bounds(mesh, entry, true);
            Material(ExportPath(kit, entry, "mtl_path"), mesh);
        }
    }

    void CheckLods(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& source = manifest["assets"][i];
            const auto& lod = source["variants"]["lod1"];
            const auto path = ExportPath(kit, lod, "obj_path");
            EXPECT_EQ(path.filename().string(), source["name"].AsString() + "_lod1.obj");
            const auto mesh = ReadMesh(path);
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(lod["triangle_count"].AsInt()));
            EXPECT_TRUE(mesh.triangles < static_cast<size_t>(source["triangle_count"].AsInt()));
            EXPECT_TRUE(lod["decimate_ratio"].AsNumber() > 0.0 && lod["decimate_ratio"].AsNumber() < 1.0);
            const bool hero =
                std::find(kit.heroes.begin(), kit.heroes.end(), source["name"].AsString()) != kit.heroes.end();
            Bounds(mesh, lod, hero);
            if (hero)
            {
                EXPECT_TRUE(mesh.faces.size() >= 2);
            }
            Material(ExportPath(kit, lod, "mtl_path"), mesh);
        }
    }

    void CheckCollisions(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (size_t i = 0; i < manifest["assets"].Size(); ++i)
        {
            const auto& source = manifest["assets"][i];
            const auto& collision = source["variants"]["collision"];
            const auto path = ExportPath(kit, collision, "obj_path");
            EXPECT_EQ(path.filename().string(), source["name"].AsString() + "_collision.obj");
            const auto mesh = ReadMesh(path);
            EXPECT_EQ(mesh.triangles, static_cast<size_t>(collision["triangle_count"].AsInt()));
            EXPECT_TRUE(mesh.triangles <= static_cast<size_t>(collision["triangle_cap"].AsInt()));
            EXPECT_TRUE(collision["triangle_cap"].AsInt() > 0 && collision["triangle_cap"].AsInt() <= 200);
            EXPECT_TRUE(collision["kind"].AsString() == "hull" || collision["kind"].AsString() == "box");
            const bool hero =
                std::find(kit.heroes.begin(), kit.heroes.end(), source["name"].AsString()) != kit.heroes.end();
            Bounds(mesh, collision, hero);
            Material(ExportPath(kit, collision, "mtl_path"), mesh);
        }
    }

    std::string Sources(const Kit& kit)
    {
        std::string result;
        for (const auto& entry : fs::recursive_directory_iterator(Root() / "GameModules" / kit.module / "Source"))
        {
            if (entry.is_regular_file() && (entry.path().extension() == ".h" || entry.path().extension() == ".cpp"))
            {
                const auto source = Read(entry.path());
                std::istringstream lines(source);
                std::string line;
                while (std::getline(lines, line))
                {
                    if (line.find("#include") != std::string::npos || line.find("# include") != std::string::npos)
                    {
                        std::replace(line.begin(), line.end(), '\\', '/');
                        EXPECT_TRUE(line.find("SparkEngine/Source") == std::string::npos);
                        EXPECT_TRUE(line.find("ThirdParty/") == std::string::npos);
                    }
                }
                // Conditional data layouts in headers break cross-DSO ELF ODR compatibility.
                if (entry.path().extension() == ".h")
                {
                    EXPECT_TRUE(source.find("#ifdef SPARK_TEST") == std::string::npos);
                    EXPECT_TRUE(source.find("#if defined(SPARK_TEST") == std::string::npos);
                }
                result += source + "\n";
            }
        }
        return result;
    }

    void CheckStagingLifetime(const Kit& kit)
    {
        const auto source = Sources(kit);
        for (const auto& name : kit.heroes)
        {
            EXPECT_TRUE(source.find(name + ".obj") != std::string::npos);
        }
        EXPECT_TRUE(source.find("info.sdkVersion = SPARK_SDK_VERSION") != std::string::npos);
        EXPECT_TRUE(source.find("IsHeadless()") != std::string::npos ||
                    source.find("OpenLiveWorldSession(") != std::string::npos);
        EXPECT_TRUE(source.find("std::isfinite(") != std::string::npos);
        EXPECT_TRUE(source.find("width <= 0 || height <= 0") != std::string::npos ||
                    source.find("!ShowcaseFrame::Drawable(width, height)") != std::string::npos);
        EXPECT_TRUE(source.find("OnUnload()") != std::string::npos);
        if (std::string_view(kit.category) != "FPS")
        {
            EXPECT_TRUE(source.find("WorldHasForeignMainCamera(") != std::string::npos);
            EXPECT_TRUE(source.find("WorldAttachOwnerProbe(") != std::string::npos);
        }
        else
        {
            EXPECT_TRUE(source.find("if (!authoredCamera)") != std::string::npos);
            EXPECT_TRUE(source.find("m_camera->Console_SetFOV(authoredFov)") != std::string::npos);
        }
        EXPECT_TRUE(source.find("WorldSetMeshProperties(") != std::string::npos ||
                    source.find("baseColorTint") != std::string::npos ||
                    source.find("WorldSetMeshTint(") != std::string::npos ||
                    source.find("LoadObj(") != std::string::npos ||
                    source.find("CreateMeshProp(") != std::string::npos);
        const std::array<std::vector<const char*>, 7> teardown{{
            {"m_stageEntities.clear()", "GetOwnedWorld()", "WorldDestroyEntity("},
            {"m_gameObjects.clear()", "Shutdown()", "m_enemies.clear()"},
            {"WorldDestroyOwnedByNonce(", "m_entities.clear()", "m_showcaseNonce = 0"},
            {"CloseSession(m_session)", "m_kitProps.clear()", "Spark::InvalidTemplateSceneSession"},
            {"RemoveTrackKit()", "m_kitEntities.clear()", "m_kitAlive && *m_kitAlive", "WorldDestroyOwnedByNonce("},
            {"DestroyOwnedEntity(m_sceneSession", "CloseSession(m_sceneSession)", "m_kitEntities.clear()"},
            {"DestroyEntities()", "m_entities.clear()", "m_sceneLifetime.expired()", "WorldDestroyOwnedByNonce("},
        }};
        const size_t index = static_cast<size_t>(&kit - Kits.data());
        for (const auto* required : teardown[index])
        {
            EXPECT_TRUE(source.find(required) != std::string::npos);
        }
    }

    void Proportion(size_t kitIndex, const char* name, int wideAxis = -1, int narrowAxis = -1)
    {
        const auto& kit = Kits[kitIndex];
        const auto manifest = Manifest(kit);
        const auto mesh = ReadMesh(ExportPath(kit, Hero(manifest, name), "obj_path"));
        std::array<double, 3> extent{};
        for (size_t axis = 0; axis < 3; ++axis)
        {
            extent[axis] = mesh.maximum[axis] - mesh.minimum[axis];
            EXPECT_TRUE(extent[axis] > 0.1 && extent[axis] < 100.0);
        }
        if (wideAxis >= 0)
        {
            EXPECT_TRUE(extent[static_cast<size_t>(wideAxis)] > extent[static_cast<size_t>(narrowAxis)]);
        }
        EXPECT_TRUE(mesh.faces.size() >= 2);
        EXPECT_NEAR(mesh.minimum[1], 0.0, 0.002);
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
        const EntityID entity = world.CreateEntity("Wave11ForeignHost");
        world.AddComponent<Transform>(entity, Transform{{11, 22, 33}, {}, {1, 1, 1}});
        world.AddComponent<Camera>(entity, Camera{73.0f, 0.1f, 5000.0f, true});
        return entity;
    }

    void CheckLiveHeroes(::World& world, const Kit& kit)
    {
        std::set<std::string> found;
        for (const auto entity : world.GetEntitiesWith<MeshRenderer>())
        {
            const auto id = static_cast<uint32_t>(entity);
            std::string mesh, material;
            float tint[4]{}, emission = 0;
            bool visible = false, shadows = false;
            ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(world, id, mesh, material, tint, emission,
                                                                         visible, shadows));
            const auto name = fs::path(mesh).stem().string();
            if (std::find(kit.heroes.begin(), kit.heroes.end(), name) == kit.heroes.end())
            {
                continue;
            }
            EXPECT_TRUE(visible && std::isfinite(emission));
            EXPECT_TRUE(found.insert(name).second);
            for (float channel : tint)
            {
                EXPECT_TRUE(std::isfinite(channel) && channel >= 0 && channel <= 1);
            }
            float position[3]{}, rotation[3]{}, scale[3]{};
            ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(world, id, position, rotation, scale));
            for (size_t axis = 0; axis < 3; ++axis)
            {
                EXPECT_TRUE(std::isfinite(position[axis]) && std::isfinite(rotation[axis]));
                EXPECT_TRUE(std::isfinite(scale[axis]) && scale[axis] > 0);
            }
        }
        EXPECT_EQ(found.size(), kit.heroes.size());
    }
} // namespace Wave11Action

TEST(Wave11BlenderAction_ShowcaseManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptManifest)
{
    Wave11Action::CheckManifest(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptDigests)
{
    Wave11Action::CheckDigests(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptHeroGeometry)
{
    Wave11Action::CheckHeroGeometry(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptLods)
{
    Wave11Action::CheckLods(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptCollisions)
{
    Wave11Action::CheckCollisions(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[0]);
}

TEST(Wave11BlenderAction_FPSStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[1]);
}

TEST(Wave11BlenderAction_MMOFPSStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[2]);
}

TEST(Wave11BlenderAction_RTSStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[3]);
}

TEST(Wave11BlenderAction_RacingStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[4]);
}

TEST(Wave11BlenderAction_PlatformerStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[5]);
}

TEST(Wave11BlenderAction_VisualScriptStagingLifetime)
{
    Wave11Action::CheckStagingLifetime(Wave11Action::Kits[6]);
}

TEST(Wave11BlenderAction_ShowcaseOrreryMonumentProportions)
{
    Wave11Action::Proportion(0, "showcase_orrery_monument", -1, -1);
}

TEST(Wave11BlenderAction_ShowcaseLightingArchPavilionProportions)
{
    Wave11Action::Proportion(0, "showcase_lighting_arch_pavilion", 0, 2);
}

TEST(Wave11BlenderAction_FpsTacticalCommandBunkerProportions)
{
    Wave11Action::Proportion(1, "fps_tactical_command_bunker", 0, 1);
}

TEST(Wave11BlenderAction_FpsArmorySupplyGantryProportions)
{
    Wave11Action::Proportion(1, "fps_armory_supply_gantry", 0, 2);
}

TEST(Wave11BlenderAction_TfPhasedRadarArrayProportions)
{
    Wave11Action::Proportion(2, "tf_phased_radar_array", -1, -1);
}

TEST(Wave11BlenderAction_TfDropshipLandingBeaconPadProportions)
{
    Wave11Action::Proportion(2, "tf_dropship_landing_beacon_pad", 0, 1);
}

TEST(Wave11BlenderAction_TfTwinAaTurretEmplacementProportions)
{
    Wave11Action::Proportion(2, "tf_twin_aa_turret_emplacement", -1, -1);
}

TEST(Wave11BlenderAction_RtsOrbitalUplinkCitadelProportions)
{
    Wave11Action::Proportion(3, "rts_orbital_uplink_citadel", 1, 2);
}

TEST(Wave11BlenderAction_RtsHeavyWarFactoryProportions)
{
    Wave11Action::Proportion(3, "rts_heavy_war_factory", 0, 1);
}

TEST(Wave11BlenderAction_RtsShieldDomeProjectorProportions)
{
    Wave11Action::Proportion(3, "rts_shield_dome_projector", -1, -1);
}

TEST(Wave11BlenderAction_RacingStartFinishTimingGantryProportions)
{
    Wave11Action::Proportion(4, "racing_start_finish_timing_gantry", 0, 2);
}

TEST(Wave11BlenderAction_RacingPitLaneServiceBayProportions)
{
    Wave11Action::Proportion(4, "racing_pit_lane_service_bay", -1, -1);
}

TEST(Wave11BlenderAction_RacingAeroPrototypeCarProportions)
{
    Wave11Action::Proportion(4, "racing_aero_prototype_car", 2, 1);
}

TEST(Wave11BlenderAction_PlatformerClockworkGearBridgeProportions)
{
    Wave11Action::Proportion(5, "platformer_clockwork_gear_bridge", 0, 1);
}

TEST(Wave11BlenderAction_PlatformerCrystalBellTowerProportions)
{
    Wave11Action::Proportion(5, "platformer_crystal_bell_tower", 1, 0);
}

TEST(Wave11BlenderAction_PlatformerSpringLauncherPadProportions)
{
    Wave11Action::Proportion(5, "platformer_spring_launcher_pad", -1, -1);
}

TEST(Wave11BlenderAction_VsLogicGateArchwayProportions)
{
    Wave11Action::Proportion(6, "vs_logic_gate_archway", 0, 2);
}

TEST(Wave11BlenderAction_VsStateMachineCorePedestalProportions)
{
    Wave11Action::Proportion(6, "vs_state_machine_core_pedestal", -1, -1);
}


TEST(Wave11BlenderAction_PrototypeHasFourUprightWheelMeshes)
{
    const auto& kit = Wave11Action::Kits[4];
    const auto manifest = Wave11Action::Manifest(kit);
    const auto mesh = Wave11Action::ReadMesh(
        Wave11Action::ExportPath(kit, Wave11Action::Hero(manifest, "racing_aero_prototype_car"), "obj_path"));
    const auto found = mesh.faces.find("Racing_asphalt_rubber");
    ASSERT_TRUE(found != mesh.faces.end());
    std::map<size_t, size_t> parent;
    const auto root = [&parent](size_t vertex)
    {
        while (parent.at(vertex) != vertex)
        {
            vertex = parent.at(vertex);
        }
        return vertex;
    };
    for (const auto& face : found->second)
    {
        for (const auto vertex : face)
        {
            parent.try_emplace(vertex, vertex);
        }
        parent[root(face[1])] = root(face[0]);
        parent[root(face[2])] = root(face[0]);
    }
    std::map<size_t, std::vector<size_t>> wheels;
    for (const auto& [vertex, ignored] : parent)
    {
        (void)ignored;
        wheels[root(vertex)].push_back(vertex);
    }
    ASSERT_EQ(wheels.size(), size_t{4});
    std::set<std::pair<bool, bool>> quadrants;
    for (const auto& [ignored, vertices] : wheels)
    {
        (void)ignored;
        std::array<double, 3> lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        for (const auto vertex : vertices)
        {
            for (size_t axis = 0; axis < 3; ++axis)
            {
                lo[axis] = (std::min)(lo[axis], mesh.vertices[vertex][axis]);
                hi[axis] = (std::max)(hi[axis], mesh.vertices[vertex][axis]);
            }
        }
        // Axles run along X. An upright wheel has matching Y/Z diameters and a narrower X tire width.
        EXPECT_TRUE(hi[0] - lo[0] < (hi[1] - lo[1]) * 0.65);
        EXPECT_NEAR(hi[1] - lo[1], hi[2] - lo[2], 0.035);
        EXPECT_NEAR(lo[1], 0.0, 0.005);
        quadrants.emplace(lo[0] + hi[0] > 0.0, lo[2] + hi[2] > 0.0);
    }
    EXPECT_EQ(quadrants.size(), size_t{4});
}

TEST(Wave11BlenderAction_TerrafrontHeadlessAndMissingPlayerProduceNoEntities)
{
    ::World world;
    Wave11Action::Context context(world);
    Terrafront::TFOutpostShowcase showcase;
    context.headless = true;
    showcase.Sync(&context, true, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
    context.headless = false;
    showcase.Sync(&context, false, 0.0);
    showcase.Sync(nullptr, true, 0.0);
    context.world = nullptr;
    showcase.Sync(&context, true, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave11BlenderAction_TerrafrontReloadIsIdempotentAndPreservesForeignEntities)
{
    ::World world;
    Wave11Action::Context context(world);
    const auto foreign = world.CreateEntity("TF_Outpost_Wave11ForeignResident");
    Terrafront::TFOutpostShowcase showcase;
    size_t expected = 0;
    for (int cycle = 0; cycle < 3; ++cycle)
    {
        showcase.Sync(&context, true, static_cast<double>(cycle));
        ASSERT_TRUE(showcase.IsBuilt());
        EXPECT_EQ(showcase.OwningWorld(), &world);
        EXPECT_EQ(world.GetEntityCount(), showcase.EntityCount() + size_t{1});
        if (cycle == 0)
        {
            expected = showcase.EntityCount();
        }
        EXPECT_EQ(showcase.EntityCount(), expected);
        showcase.Sync(&context, true, 0.5 + static_cast<double>(cycle));
        EXPECT_EQ(showcase.EntityCount(), expected);
        showcase.Clear(&context);
        showcase.Clear(&context);
        EXPECT_FALSE(showcase.IsBuilt());
        EXPECT_EQ(showcase.EntityCount(), size_t{0});
        EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
        EXPECT_EQ(world.GetEntityCount(), size_t{1});
        EXPECT_TRUE(world.GetRegistry().valid(foreign));
    }
}

TEST(Wave11BlenderAction_TerrafrontSuspendsOnLostPlayerAndHeadlessTransition)
{
    ::World world;
    Wave11Action::Context context(world);
    const auto host = Wave11Action::HostCamera(world);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&context, true);
    ASSERT_TRUE(showcase.IsBuilt());
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
    const auto count = world.GetEntityCount();
    showcase.Sync(&context, false);
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_FALSE(showcase.IsBuilt());
    showcase.Sync(&context, true);
    EXPECT_EQ(world.GetEntityCount(), count);
    context.headless = true;
    showcase.Sync(&context, true);
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(showcase.OwningWorld(), nullptr);
}

TEST(Wave11BlenderAction_TerrafrontWorldSwapCleansOnlyOriginalOwner)
{
    ::World first, second;
    Wave11Action::Context context(first);
    const auto firstForeign = first.CreateEntity("Wave11FirstForeign");
    const auto secondForeign = second.CreateEntity("Wave11SecondForeign");
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&context, true);
    ASSERT_TRUE(showcase.IsBuilt());
    const auto count = showcase.EntityCount();
    context.world = &second;
    showcase.Sync(&context, true);
    EXPECT_EQ(showcase.OwningWorld(), &second);
    EXPECT_EQ(first.GetEntityCount(), size_t{1});
    EXPECT_EQ(second.GetEntityCount(), count + size_t{1});
    EXPECT_TRUE(first.GetRegistry().valid(firstForeign));
    EXPECT_TRUE(second.GetRegistry().valid(secondForeign));
    showcase.Clear(&context);
    EXPECT_EQ(second.GetEntityCount(), size_t{1});
}

TEST(Wave11BlenderAction_TerrafrontCameraYieldsToDynamicHostAndRecovers)
{
    ::World world;
    Wave11Action::Context context(world);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&context, true);
    const auto original = static_cast<EntityID>(showcase.CameraEntity());
    ASSERT_TRUE(world.GetRegistry().valid(original));
    const size_t initialCount = world.GetEntityCount();
    const auto host = Wave11Action::HostCamera(world);
    showcase.Sync(&context, true, 1.0);
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
    EXPECT_FALSE(world.GetRegistry().valid(original));
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    ASSERT_TRUE(world.GetComponent<Camera>(host) != nullptr);
    ASSERT_TRUE(world.GetComponent<Transform>(host) != nullptr);
    EXPECT_TRUE(world.GetComponent<Camera>(host)->isMainCamera);
    EXPECT_NEAR(world.GetComponent<Camera>(host)->fov, 73.0f, 0.0001f);
    EXPECT_NEAR(world.GetComponent<Transform>(host)->position.x, 11.0f, 0.0001f);
    world.DestroyEntity(host);
    showcase.Sync(&context, true, 2.0);
    ASSERT_TRUE(showcase.CameraEntity() != UINT32_MAX);
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    showcase.Clear(&context);
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave11BlenderAction_TerrafrontHeroesRemainFiniteAndFramedAcrossOverviewCycle)
{
    ::World world;
    Wave11Action::Context context(world);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&context, true);
    ASSERT_TRUE(showcase.IsBuilt());
    const auto& kit = Wave11Action::Kits[2];
    const auto manifest = Wave11Action::Manifest(kit);
    std::set<std::string> observed;
    constexpr double radians = 0.017453292519943295;
    const double focal = 360.0 / std::tan(Terrafront::OutpostShowcaseDetail::OverviewFov * 0.5 * radians);
    for (const auto entity : world.GetEntitiesWith<MeshRenderer>())
    {
        std::string meshPath, materialPath;
        float tint[4]{}, emissive = 0.0f;
        bool visible = false, castShadows = false;
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(
            world, static_cast<uint32_t>(entity), meshPath, materialPath, tint, emissive, visible, castShadows));
        const auto name = Wave11Action::fs::path(meshPath).stem().string();
        if (std::find(kit.heroes.begin(), kit.heroes.end(), name) == kit.heroes.end())
        {
            continue;
        }
        observed.insert(name);
        EXPECT_TRUE(visible);
        for (const float channel : tint)
        {
            EXPECT_TRUE(std::isfinite(channel) && channel >= 0.0f && channel <= 1.0f);
        }
        float position[3]{}, rotation[3]{}, scale[3]{};
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(world, static_cast<uint32_t>(entity), position,
                                                                rotation, scale));
        const auto& record = Wave11Action::Hero(manifest, name);
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_TRUE(std::isfinite(position[axis]) && std::isfinite(rotation[axis]) && std::isfinite(scale[axis]));
            EXPECT_TRUE(scale[axis] > 0.0f);
        }
        EXPECT_NEAR(rotation[0], 0.0f, 0.0001f);
        EXPECT_NEAR(rotation[2], 0.0f, 0.0001f);
        const double objectYaw = rotation[1] * radians;
        for (int sample = 0; sample <= 12; ++sample)
        {
            const auto pose = Terrafront::OutpostShowcaseDetail::Overview(sample * 78.53981633974483 / 12.0, 24.0f);
            const auto angles = Terrafront::OutpostShowcaseDetail::LookAt(pose.eyeX, pose.eyeY, pose.eyeZ, pose.targetX,
                                                                          pose.targetY, pose.targetZ);
            const double yaw = angles.yaw * radians, pitch = angles.pitch * radians;
            for (unsigned corner = 0; corner < 8; ++corner)
            {
                std::array<double, 3> local{};
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    local[axis] =
                        record["bounds"][(corner & (1u << axis)) != 0 ? "max" : "min"][axis].AsNumber() * scale[axis];
                }
                const double dx =
                    position[0] + local[0] * std::cos(objectYaw) + local[2] * std::sin(objectYaw) - pose.eyeX;
                const double dy = position[1] + local[1] - pose.eyeY;
                const double dz =
                    position[2] - local[0] * std::sin(objectYaw) + local[2] * std::cos(objectYaw) - pose.eyeZ;
                const double ahead = dx * std::sin(yaw) + dz * std::cos(yaw);
                const double depth = ahead * std::cos(pitch) - dy * std::sin(pitch);
                ASSERT_TRUE(std::isfinite(depth) && depth > 0.3);
                const double u = 640.0 + focal * (dx * std::cos(yaw) - dz * std::sin(yaw)) / depth;
                const double v = 360.0 - focal * (ahead * std::sin(pitch) + dy * std::cos(pitch)) / depth;
                EXPECT_TRUE(u > 4.0 && u < 1276.0);
                EXPECT_TRUE(v > 4.0 && v < 716.0);
            }
        }
    }
    EXPECT_EQ(observed.size(), kit.heroes.size());
    showcase.Clear(&context);
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave11BlenderAction_ShowcaseDeltaAndMinimizedResizeBoundaries)
{
    EXPECT_EQ(ShowcaseFrame::Seconds(-1.0f), 0.0f);
    EXPECT_EQ(ShowcaseFrame::Seconds(0.0f), 0.0f);
    EXPECT_EQ(ShowcaseFrame::Seconds(std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_EQ(ShowcaseFrame::Seconds(std::numeric_limits<float>::infinity()), 0.0f);
    EXPECT_EQ(ShowcaseFrame::Seconds((std::numeric_limits<float>::max)()), 0.25f);
    EXPECT_EQ(ShowcaseFrame::Seconds(0.016f), 0.016f);
    EXPECT_FALSE(ShowcaseFrame::Drawable(0, 720));
    EXPECT_FALSE(ShowcaseFrame::Drawable(1280, 0));
    EXPECT_FALSE(ShowcaseFrame::Drawable(-1, 720));
    EXPECT_TRUE(ShowcaseFrame::Drawable(1280, 720));
}

TEST(Wave11BlenderAction_OverviewExtremeTimesRemainFinite)
{
    for (double time : {-1.0, 0.0, 0.016, 1.0e30, (std::numeric_limits<double>::max)(),
                        std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
    {
        const auto pose = Terrafront::OutpostShowcaseDetail::Overview(time, 24.0f);
        const auto angles = Terrafront::OutpostShowcaseDetail::LookAt(pose.eyeX, pose.eyeY, pose.eyeZ, pose.targetX,
                                                                      pose.targetY, pose.targetZ);
        EXPECT_TRUE(std::isfinite(pose.eyeX) && std::isfinite(pose.eyeY) && std::isfinite(pose.eyeZ));
        EXPECT_TRUE(std::isfinite(angles.pitch) && std::isfinite(angles.yaw));
        EXPECT_TRUE(pose.eyeY > 24.0f);
        EXPECT_TRUE(angles.pitch > 0.0f && angles.pitch < 90.0f);
    }
}

TEST(Wave11BlenderAction_GalleryReloadAndCameraHandoff)
{
    World world;
    Wave11Action::Context context(world);
    const auto sentinel = world.CreateEntity("GalleryHost");
    for (int load = 0; load < 2; ++load)
    {
        GameplayShowcase gallery;
        ASSERT_TRUE(gallery.Initialize(&context));
        Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[0]);
        const auto host = Wave11Action::HostCamera(world);
        gallery.Update(0.016f);
        EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
        ASSERT_TRUE(world.GetRegistry().valid(host));
        world.DestroyEntity(host);
        gallery.Update(0.016f);
        EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
        gallery.Shutdown();
        EXPECT_TRUE(world.GetRegistry().valid(sentinel));
        EXPECT_EQ(world.GetEntityCount(), size_t{1});
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave11BlenderAction_RtsPerimeterSurvivesCameraHandoffAndReset)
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
    const auto host = Wave11Action::HostCamera(world);
    ASSERT_TRUE(simulation.Initialize(&context, {&units, &buildings, &resources, &commands, &fog, &match}));
    ASSERT_TRUE(demo.Initialize(&context, &units, &buildings, &resources, &commands, &fog, &match, &simulation));
    Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[3]);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    ASSERT_TRUE(world.GetRegistry().valid(host));
    world.DestroyEntity(host);
    demo.SyncKitProps();
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    ASSERT_TRUE(demo.Reset());
    Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[3]);
    demo.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave11BlenderAction_PlatformerRestagesOneLandmarkSetPerLevel)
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
    const auto host = Wave11Action::HostCamera(world);
    {
        Platformer::PlatformerLevelFlow levelFlow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(levelFlow.StartLevel(0));
        Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[5]);
        EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
        const auto count = world.GetEntityCount();
        ASSERT_TRUE(levelFlow.StartLevel(0));
        EXPECT_EQ(world.GetEntityCount(), count);
        Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[5]);
    }
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave11BlenderAction_RacingTrackAndChaseCameraMoveToReplacementWorld)
{
    World first, second;
    Wave11Action::Context context(first);
    const auto host = Wave11Action::HostCamera(second);
    Racing::RacingTrackSystem track;
    Racing::RacingCameraSystem camera;
    ASSERT_TRUE(track.Initialize(&context));
    ASSERT_TRUE(camera.Initialize(&context));
    camera.SetTarget(200, 0, 0, 0, 0);
    Wave11Action::CheckLiveHeroes(first, Wave11Action::Kits[4]);
    context.world = &second;
    track.Update(0.016f);
    camera.Update(0.016f);
    EXPECT_EQ(first.GetEntityCount(), size_t{0});
    Wave11Action::CheckLiveHeroes(second, Wave11Action::Kits[4]);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(second).size(), size_t{1});
    camera.Shutdown();
    track.Shutdown();
    EXPECT_TRUE(second.GetRegistry().valid(host));
    EXPECT_EQ(second.GetEntityCount(), size_t{1});
}
#endif

#ifdef SPARK_ANGELSCRIPT_SUPPORT
TEST(Wave11BlenderAction_BlueprintLabRespawnLeavesOnlyHostCamera)
{
    World world;
    Wave11Action::Context context(world);
    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());
    const auto host = Wave11Action::HostCamera(world);
    {
        Spark::VisualScriptDemo::DemoWorld demo(world, engine, &context);
        const std::array roots{Wave11Action::Root() / "GameModules/SparkGameVisualScript/Assets/Scripts/Generated"};
        ASSERT_TRUE(demo.LoadScripts(roots));
        for (int i = 0; i < 2; ++i)
        {
            ASSERT_TRUE(demo.Spawn());
            Wave11Action::CheckLiveHeroes(world, Wave11Action::Kits[6]);
            EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
            demo.DestroyEntities();
            EXPECT_EQ(world.GetEntityCount(), size_t{1});
            EXPECT_TRUE(world.GetRegistry().valid(host));
        }
    }
    engine.Shutdown();
}
#endif
