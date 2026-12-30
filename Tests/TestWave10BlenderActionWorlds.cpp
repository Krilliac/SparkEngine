// Wave 10 action-world asset and production-source regression contracts.
// Exercises the ECS camera lifecycle and inspects shipped files. Rendered interaction is a separate check.
#include "TestFramework.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGame/Source/Core/ShowcaseFrame.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostCamera.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Wave10Action
{
    namespace fs = std::filesystem;

    // Borrow the test World and report a windowed client without starting the renderer.
    class ShowcaseContext final : public Spark::IEngineContext
    {
      public:
        explicit ShowcaseContext(::World& world) : m_world(world) {}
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
        ::World* GetWorld() override { return &m_world; }
        const ::World* GetWorld() const override { return &m_world; }
        bool IsHeadless() const override { return false; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }

      private:
        ::World& m_world;
    };

    struct Kit
    {
        const char* module;
        const char* category;
        const char* author;
    };

    constexpr std::array<Kit, 7> Kits{{
        {"SparkGame", "Showcase", "showcase"},
        {"SparkGameFPS", "FPS", "fps"},
        {"SparkGameMMOFPS", "MMOFPS", "mmofps"},
        {"SparkGameRTS", "RTS", "rts"},
        {"SparkGameRacing", "Racing", "racing"},
        {"SparkGamePlatformer", "Platformer", "platformer"},
        {"SparkGameVisualScript", "VisualScript", "visualscript"},
    }};

    fs::path Root()
    {
        const std::array<fs::path, 2> starts{fs::absolute(fs::path(__FILE__)).parent_path(), fs::current_path()};
        for (auto path : starts)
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
        throw std::runtime_error("Cannot locate the Wave 10 source checkout");
    }

    std::string Read(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
        {
            throw std::runtime_error("Cannot read " + path.generic_string());
        }
        std::ostringstream result;
        result << stream.rdbuf();
        return result.str();
    }

    // The manifest reader supports the generated JSON schema, including escaped strings.
    // Values stay as views so nested variant fields cannot be mistaken for source fields.
    std::string_view Trim(std::string_view value)
    {
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos)
        {
            return {};
        }
        value.remove_prefix(first);
        return value.substr(0, value.find_last_not_of(" \t\r\n") + 1);
    }

    size_t ValueEnd(std::string_view value, size_t start)
    {
        bool quoted = false;
        bool escaped = false;
        int depth = 0;
        for (size_t i = start; i < value.size(); ++i)
        {
            const char c = value[i];
            if (quoted)
            {
                if (escaped)
                {
                    escaped = false;
                }
                else if (c == '\\')
                {
                    escaped = true;
                }
                else if (c == '"')
                {
                    quoted = false;
                    if (depth == 0)
                    {
                        return i + 1;
                    }
                }
                continue;
            }
            if (c == '"')
            {
                quoted = true;
            }
            else if (c == '{' || c == '[')
            {
                ++depth;
            }
            else if (c == '}' || c == ']')
            {
                if (--depth == 0)
                {
                    return i + 1;
                }
            }
            else if (depth == 0 && (c == ',' || c == '\n' || c == '\r'))
            {
                return i;
            }
        }
        return value.size();
    }

    std::string_view Field(std::string_view object, std::string_view key)
    {
        object = Trim(object);
        if (object.empty() || object.front() != '{')
        {
            throw std::runtime_error("Expected JSON object");
        }
        size_t at = 1;
        while (at < object.size())
        {
            at = object.find_first_not_of(" \t\r\n,", at);
            if (at == std::string_view::npos || object[at] == '}')
            {
                break;
            }
            const size_t keyEnd = ValueEnd(object, at);
            const auto name = object.substr(at + 1, keyEnd - at - 2);
            at = object.find(':', keyEnd);
            if (at == std::string_view::npos)
            {
                break;
            }
            at = object.find_first_not_of(" \t\r\n", at + 1);
            const size_t end = ValueEnd(object, at);
            if (name == key)
            {
                return Trim(object.substr(at, end - at));
            }
            at = end;
        }
        throw std::runtime_error("Missing manifest field " + std::string(key));
    }

    std::string Text(std::string_view object, std::string_view key)
    {
        const auto value = Field(object, key);
        if (value.size() < 2 || value.front() != '"' || value.back() != '"' ||
            value.find('\\') != std::string_view::npos)
        {
            throw std::runtime_error("Expected canonical unescaped manifest string");
        }
        return std::string(value.substr(1, value.size() - 2));
    }

    size_t Number(std::string_view object, std::string_view key)
    {
        const auto value = Field(object, key);
        size_t used = 0;
        const auto result = std::stoull(std::string(value), &used);
        if (used != value.size())
        {
            throw std::runtime_error("Expected nonnegative integer");
        }
        return static_cast<size_t>(result);
    }

    std::vector<std::string_view> Assets(std::string_view manifest)
    {
        const auto array = Field(manifest, "assets");
        std::vector<std::string_view> result;
        size_t at = 1;
        while ((at = array.find_first_not_of(" \r\n\t,", at)) != std::string_view::npos && array[at] != ']')
        {
            const auto end = ValueEnd(array, at);
            result.push_back(array.substr(at, end - at));
            at = end;
        }
        return result;
    }

    std::string Manifest(const Kit& kit)
    {
        return Read(Root() / "Art/Blender" / kit.module / "provenance.json");
    }

    fs::path AssetPath(const Kit& kit, std::string_view entry, std::string_view field)
    {
        const fs::path relative(Text(entry, field));
        const std::string prefix = "Assets/Models/" + std::string(kit.category) + "/";
        if (relative.is_absolute() || relative.generic_string().find(prefix) != 0)
        {
            throw std::runtime_error("Asset escapes its owned model directory");
        }
        for (const auto& part : relative)
        {
            if (part == "..")
            {
                throw std::runtime_error("Parent traversal in manifest");
            }
        }
        if (std::string_view(kit.category) == "MMOFPS" && relative.generic_string().find(prefix + "Kit/") != 0)
        {
            throw std::runtime_error("MMOFPS asset is outside Kit");
        }
        return Root() / relative;
    }

    struct Mesh
    {
        std::vector<std::array<double, 3>> vertices;
        size_t triangles = 0;
        size_t normals = 0;
        std::array<double, 3> minimum{INFINITY, INFINITY, INFINITY};
        std::array<double, 3> maximum{-INFINITY, -INFINITY, -INFINITY};
        std::set<std::string> materials;
        std::string library;
    };

    Mesh ReadMesh(const fs::path& path)
    {
        Mesh mesh;
        std::ifstream file(path);
        if (!file)
        {
            throw std::runtime_error("Missing OBJ " + path.generic_string());
        }
        std::set<std::array<size_t, 3>> triangles;
        std::map<std::pair<size_t, size_t>, unsigned> edges;
        std::string line;
        while (std::getline(file, line))
        {
            std::istringstream input(line);
            std::string kind;
            input >> kind;
            if (kind == "v" || kind == "vn")
            {
                std::array<double, 3> point{};
                if (!(input >> point[0] >> point[1] >> point[2]) ||
                    !std::all_of(point.begin(), point.end(), [](double v) { return std::isfinite(v); }))
                {
                    throw std::runtime_error("Nonfinite or malformed OBJ vertex/normal");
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
                else
                {
                    const double norm = point[0] * point[0] + point[1] * point[1] + point[2] * point[2];
                    if (std::abs(norm - 1.0) > 0.00025)
                    {
                        throw std::runtime_error("OBJ normal is not unit length");
                    }
                    ++mesh.normals;
                }
            }
            else if (kind == "f")
            {
                std::string token;
                std::array<size_t, 3> triangle{};
                size_t corners = 0;
                while (input >> token)
                {
                    const auto index = std::stoll(token.substr(0, token.find('/')));
                    if (index < 1 || static_cast<size_t>(index) > mesh.vertices.size())
                    {
                        throw std::runtime_error("OBJ face references an invalid vertex");
                    }
                    const auto slash = token.rfind('/');
                    if (slash == std::string::npos || corners >= triangle.size())
                    {
                        throw std::runtime_error("Invalid triangle or missing normal");
                    }
                    const auto normal = std::stoull(token.substr(slash + 1));
                    if (normal == 0 || normal > mesh.normals)
                    {
                        throw std::runtime_error("Face references an invalid normal");
                    }
                    triangle[corners++] = static_cast<size_t>(index);
                }
                if (corners != 3)
                {
                    throw std::runtime_error("Exported OBJ must be triangulated");
                }
                for (size_t i = 0; i < triangle.size(); ++i)
                {
                    const auto a = triangle[i];
                    const auto b = triangle[(i + 1) % 3];
                    if (a == b || ++edges[{a, b}] != 1)
                    {
                        throw std::runtime_error("Collapsed edge or inconsistent face winding in " + path.string());
                    }
                }
                // Two opposite faces can pass the edge check on a collapsed LOD fitting.
                std::sort(triangle.begin(), triangle.end());
                if (!triangles.insert(triangle).second)
                {
                    throw std::runtime_error("Coincident triangle in " + path.string());
                }
                ++mesh.triangles;
            }
            else if (kind == "usemtl")
            {
                std::string name;
                input >> name;
                mesh.materials.insert(name);
            }
            else if (kind == "mtllib")
            {
                input >> mesh.library;
            }
        }
        if (mesh.vertices.empty() || mesh.triangles == 0 || mesh.normals == 0)
        {
            throw std::runtime_error("OBJ lacks drawable geometry or normals");
        }
        for (const auto& edge : edges)
        {
            if (!edges.contains({edge.first.second, edge.first.first}))
            {
                throw std::runtime_error("Open boundary edge in " + path.string());
            }
        }
        return mesh;
    }

    std::array<double, 3> Vector(std::string_view value)
    {
        std::string input(value);
        std::replace(input.begin(), input.end(), ',', ' ');
        std::replace(input.begin(), input.end(), '[', ' ');
        std::replace(input.begin(), input.end(), ']', ' ');
        std::istringstream stream(input);
        std::array<double, 3> result{};
        if (!(stream >> result[0] >> result[1] >> result[2]))
        {
            throw std::runtime_error("Malformed manifest bounds");
        }
        return result;
    }

    void CheckBounds(const Mesh& mesh, std::string_view entry, bool requireGroundContact = false)
    {
        const auto bounds = Field(entry, "bounds");
        const auto minimum = Vector(Field(bounds, "min"));
        const auto maximum = Vector(Field(bounds, "max"));
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_TRUE(std::isfinite(minimum[axis]));
            EXPECT_TRUE(std::isfinite(maximum[axis]));
            EXPECT_TRUE(maximum[axis] > minimum[axis]);
            EXPECT_TRUE(std::abs(minimum[axis] - mesh.minimum[axis]) <= 0.000002);
            EXPECT_TRUE(std::abs(maximum[axis] - mesh.maximum[axis]) <= 0.000002);
        }
        if (requireGroundContact)
        {
            EXPECT_TRUE(std::abs(mesh.minimum[1]) < 0.002);
        }
    }

    void CheckMaterial(const fs::path& path, const Mesh& mesh)
    {
        EXPECT_TRUE(mesh.library == path.filename().generic_string());
        std::istringstream lines(Read(path));
        std::string line;
        std::set<std::string> defined;
        std::set<std::string> diffuse;
        std::string current;
        while (std::getline(lines, line))
        {
            std::istringstream words(line);
            std::string key;
            words >> key;
            if (key == "newmtl")
            {
                words >> current;
                EXPECT_TRUE(!current.empty());
                EXPECT_TRUE(defined.insert(current).second);
            }
            else if (key == "Kd")
            {
                std::array<double, 3> color{};
                ASSERT_TRUE(static_cast<bool>(words >> color[0] >> color[1] >> color[2]));
                for (double value : color)
                {
                    EXPECT_TRUE(std::isfinite(value) && value >= 0.0 && value <= 1.0);
                }
                diffuse.insert(current);
            }
        }
        EXPECT_TRUE(!mesh.materials.empty());
        for (const auto& material : mesh.materials)
        {
            EXPECT_TRUE(defined.count(material) == 1);
            EXPECT_TRUE(diffuse.count(material) == 1);
        }
    }

    void CheckManifest(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        if (std::string_view(kit.category) != "Showcase")
        {
            const auto support = Field(manifest, "author_support");
            const auto showcase = Manifest(Kits[0]);
            EXPECT_TRUE(Text(support, "path") == "tools/blender/author_showcase_kit.py");
            EXPECT_TRUE(Text(support, "sha256") == Text(Field(showcase, "author_script"), "sha256"));
        }
        EXPECT_TRUE(Number(manifest, "schema_version") == 1);
        EXPECT_TRUE(Text(manifest, "module") == kit.module);
        EXPECT_TRUE(Text(manifest, "blender_version") == "5.2.1 LTS");
        EXPECT_TRUE(Text(Field(manifest, "author_script"), "path") ==
                    "tools/blender/author_" + std::string(kit.author) + "_kit.py");
        EXPECT_TRUE(Text(Field(manifest, "library"), "path") == "tools/blender/spark_kit.py");
        EXPECT_TRUE(Text(Field(manifest, "library"), "sha256") ==
                    "cd4174401698ae530caabaaf6fd76aca26382e720d5055bd2e24a18b31b22189");
        const fs::path blend(Text(Field(manifest, "blend"), "path"));
        EXPECT_TRUE(blend.generic_string().find("Art/Blender/" + std::string(kit.module) + "/") == 0);
        EXPECT_TRUE(fs::is_regular_file(Root() / blend));
        EXPECT_TRUE(fs::file_size(Root() / blend) > 1024);
        const auto assets = Assets(manifest);
        const std::map<std::string, std::set<std::string>> rosters{
            {"Showcase",
             {"display_pedestal", "info_signpost", "supply_crate", "light_pylon", "solar_trophy", "gallery_frame"}},
            {"FPS", {"cover_barrier", "ammo_crate", "spawn_pad", "target_dummy", "weapon_rack", "radar_terminal"}},
            {"MMOFPS",
             {"supply_drop_pod", "deployable_barricade", "comms_relay", "vehicle_pad", "outpost_bunker",
              "defense_turret", "energy_barrier", "field_rover"}},
            {"RTS",
             {"command_center", "barracks", "rally_flag", "command_center_crimson", "barracks_crimson",
              "rally_flag_crimson", "resource_node", "unit_marker", "refinery", "defense_turret", "harvester",
              "unit_sentinel"}},
            {"Racing",
             {"barrier_segment", "traffic_cone", "checkpoint_arch", "start_gantry", "tyre_stack", "race_car",
              "grandstand"}},
            {"Platformer",
             {"floating_platform", "coin", "spring_pad", "spike_hazard", "goal_flag", "gem", "checkpoint_beacon",
              "goal_arch"}},
            {"VisualScript", {"lever", "sliding_door", "pressure_plate", "signal_lamp", "logic_gate", "energy_node"}},
        };
        std::set<std::string> names;
        for (const auto entry : assets)
        {
            EXPECT_TRUE(names.insert(Text(entry, "name")).second);
            EXPECT_TRUE(Number(entry, "triangle_budget") > 0);
            EXPECT_TRUE(Text(entry, "obj_sha256").size() == 64);
            EXPECT_TRUE(Text(entry, "mtl_sha256").size() == 64);
            const auto source = AssetPath(kit, entry, "obj_path");
            EXPECT_TRUE(source.filename() == Text(entry, "name") + ".obj");
            const auto variants = Field(entry, "variants");
            for (const auto* variant : {"lod1", "collision"})
            {
                const auto object = Field(variants, variant);
                const auto path = AssetPath(kit, object, "obj_path");
                EXPECT_TRUE(path.filename() == Text(entry, "name") + "_" + variant + ".obj");
                EXPECT_TRUE(fs::is_regular_file(path));
                EXPECT_TRUE(fs::is_regular_file(AssetPath(kit, object, "mtl_path")));
            }
        }
        EXPECT_TRUE(names == rosters.at(kit.category));
    }

    void CheckSourceGeometry(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (const auto entry : Assets(manifest))
        {
            const auto mesh = ReadMesh(AssetPath(kit, entry, "obj_path"));
            EXPECT_TRUE(mesh.triangles == Number(entry, "triangle_count"));
            EXPECT_TRUE(mesh.triangles <= Number(entry, "triangle_budget"));
            CheckBounds(mesh, entry, true);
            CheckMaterial(AssetPath(kit, entry, "mtl_path"), mesh);
        }
    }

    void CheckVariants(const Kit& kit)
    {
        const auto manifest = Manifest(kit);
        for (const auto entry : Assets(manifest))
        {
            const size_t sourceTriangles = Number(entry, "triangle_count");
            const auto variants = Field(entry, "variants");
            const auto lod = Field(variants, "lod1");
            const auto collision = Field(variants, "collision");
            const auto lodMesh = ReadMesh(AssetPath(kit, lod, "obj_path"));
            const auto collisionMesh = ReadMesh(AssetPath(kit, collision, "obj_path"));
            EXPECT_TRUE(lodMesh.triangles == Number(lod, "triangle_count"));
            EXPECT_TRUE(lodMesh.triangles < sourceTriangles);
            EXPECT_TRUE(collisionMesh.triangles == Number(collision, "triangle_count"));
            EXPECT_TRUE(collisionMesh.triangles <= Number(collision, "triangle_cap"));
            EXPECT_TRUE(Number(collision, "triangle_cap") <= 200);
            CheckBounds(lodMesh, lod);
            CheckBounds(collisionMesh, collision);
            CheckMaterial(AssetPath(kit, lod, "mtl_path"), lodMesh);
            CheckMaterial(AssetPath(kit, collision, "mtl_path"), collisionMesh);
        }
    }

    std::string ModuleSources(const Kit& kit)
    {
        std::string result;
        for (const auto& entry : fs::recursive_directory_iterator(Root() / "GameModules" / kit.module / "Source"))
        {
            if (entry.is_regular_file() && (entry.path().extension() == ".cpp" || entry.path().extension() == ".h"))
            {
                result += Read(entry.path()) + "\n";
            }
        }
        return result;
    }

    void CheckModuleBoundary(const Kit& kit)
    {
        const auto source = ModuleSources(kit);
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
        EXPECT_TRUE(source.find("info.sdkVersion = SPARK_SDK_VERSION") != std::string::npos);
        EXPECT_TRUE(source.find("ConsoleHasCommand") == std::string::npos);
        EXPECT_TRUE(source.find("RegisterCommand(") != std::string::npos);
        EXPECT_TRUE(source.find("UnregisterCommand(") != std::string::npos);
        EXPECT_TRUE(source.find("std::isfinite(") != std::string::npos);
        EXPECT_TRUE(source.find("width <= 0 || height <= 0") != std::string::npos ||
                    source.find("!ShowcaseFrame::Drawable(width, height)") != std::string::npos);
        EXPECT_TRUE(source.find("IsHeadless()") != std::string::npos ||
                    source.find("OpenLiveWorldSession(") != std::string::npos);
        const std::string owner =
            std::string_view(kit.category) == "MMOFPS" ? "m_commands"
            : (std::string_view(kit.category) == "FPS" || std::string_view(kit.category) == "Racing")
                ? "m_registeredConsoleCommands"
                : "m_consoleCommands";
        EXPECT_TRUE(source.find(owner + ".clear()") != std::string::npos);
        EXPECT_TRUE(source.find(owner + ".emplace_back(") != std::string::npos ||
                    source.find("m_registeredNames.push_back(name)") != std::string::npos);
        EXPECT_TRUE(source.find(": " + owner + ")") != std::string::npos);
    }

    void CheckStaging(const Kit& kit)
    {
        const auto source = ModuleSources(kit);
        const auto manifest = Manifest(kit);
        std::set<std::string> stagedAssets;
        for (const auto asset : Assets(manifest))
        {
            const auto name = Text(asset, "name");
            EXPECT_TRUE(fs::is_regular_file(AssetPath(kit, asset, "obj_path")));
            if (source.find(name + ".obj") != std::string::npos)
            {
                stagedAssets.insert(name);
            }
        }
        if (std::string_view(kit.category) == "RTS")
        {
            // Wave 5 checks the eight initial meshes live. Turrets and refineries can be built later.
            const std::set<std::string> structuresAndMarkers{
                "command_center",     "command_center_crimson", "barracks",    "barracks_crimson", "rally_flag",
                "rally_flag_crimson", "resource_node",          "unit_marker", "defense_turret",   "refinery"};
            EXPECT_TRUE(stagedAssets == structuresAndMarkers);
            EXPECT_STR_CONTAINS(source, "__spark_primitive_Cube.obj");
            EXPECT_STR_CONTAINS(source, "__spark_primitive_Cylinder.obj");
        }
        else
        {
            EXPECT_TRUE(stagedAssets.size() == Assets(manifest).size());
        }
        EXPECT_TRUE(source.find("WorldSetMeshProperties(") != std::string::npos ||
                    source.find("baseColorTint") != std::string::npos ||
                    source.find("WorldSetMeshTint(") != std::string::npos ||
                    source.find("LoadObj(") != std::string::npos ||
                    source.find("CreateMeshProp(") != std::string::npos);
        EXPECT_TRUE(source.find("WorldEnsureMainCamera(") != std::string::npos ||
                    source.find("WorldHasForeignMainCamera(") != std::string::npos ||
                    source.find("EnsureCamera(") != std::string::npos ||
                    source.find("CreateMainCamera(") != std::string::npos ||
                    source.find("authoredCamera") != std::string::npos);
        EXPECT_TRUE(source.find("WorldDestroyOwnedByNonce(") != std::string::npos ||
                    source.find("WorldDestroyEntity(") != std::string::npos ||
                    source.find("DestroyOwnedEntity(") != std::string::npos ||
                    source.find("DestroyObject(") != std::string::npos ||
                    source.find("m_gameObjects.clear()") != std::string::npos ||
                    source.find("CloseSession(") != std::string::npos);
    }

    void CheckLiteralCameraArray(const std::string& source, std::string_view name)
    {
        const auto declaration = source.find(name);
        ASSERT_TRUE(declaration != std::string::npos);
        const auto start = source.find('{', declaration);
        const auto end = source.find('}', start);
        ASSERT_TRUE(start != std::string::npos && end != std::string::npos);
        std::string values = source.substr(start + 1, end - start - 1);
        values.erase(std::remove(values.begin(), values.end(), 'f'), values.end());
        std::replace(values.begin(), values.end(), ',', ' ');
        std::istringstream input(values);
        for (size_t axis = 0; axis < 3; ++axis)
        {
            double value = std::numeric_limits<double>::quiet_NaN();
            ASSERT_TRUE(static_cast<bool>(input >> value));
            EXPECT_TRUE(std::isfinite(value));
            EXPECT_TRUE(std::abs(value) < 10000.0);
        }
        std::string extra;
        EXPECT_TRUE(!(input >> extra));
    }
} // namespace Wave10Action

// Each module has separate tests so a missing generated kit cannot conceal failures in another kit.
TEST(Wave10BlenderAction_ShowcaseManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[0]);
}
TEST(Wave10BlenderAction_FPSManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[1]);
}
TEST(Wave10BlenderAction_MMOFPSManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[2]);
}
TEST(Wave10BlenderAction_RTSManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[3]);
}
TEST(Wave10BlenderAction_RacingManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[4]);
}
TEST(Wave10BlenderAction_PlatformerManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[5]);
}
TEST(Wave10BlenderAction_VisualScriptManifest)
{
    Wave10Action::CheckManifest(Wave10Action::Kits[6]);
}

TEST(Wave10BlenderAction_ShowcaseGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[0]);
}
TEST(Wave10BlenderAction_FPSGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[1]);
}
TEST(Wave10BlenderAction_MMOFPSGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[2]);
}
TEST(Wave10BlenderAction_RTSGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[3]);
}
TEST(Wave10BlenderAction_RacingGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[4]);
}
TEST(Wave10BlenderAction_PlatformerGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[5]);
}
TEST(Wave10BlenderAction_VisualScriptGeometry)
{
    Wave10Action::CheckSourceGeometry(Wave10Action::Kits[6]);
}

TEST(Wave10BlenderAction_ShowcaseLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[0]);
}
TEST(Wave10BlenderAction_FPSLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[1]);
}
TEST(Wave10BlenderAction_MMOFPSLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[2]);
}
TEST(Wave10BlenderAction_RTSLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[3]);
}
TEST(Wave10BlenderAction_RacingLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[4]);
}
TEST(Wave10BlenderAction_PlatformerLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[5]);
}
TEST(Wave10BlenderAction_VisualScriptLodAndCollision)
{
    Wave10Action::CheckVariants(Wave10Action::Kits[6]);
}

TEST(Wave10BlenderAction_ShowcasePublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[0]);
}
TEST(Wave10BlenderAction_FPSPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[1]);
}
TEST(Wave10BlenderAction_MMOFPSPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[2]);
}
TEST(Wave10BlenderAction_RTSPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[3]);
}
TEST(Wave10BlenderAction_RacingPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[4]);
}
TEST(Wave10BlenderAction_PlatformerPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[5]);
}
TEST(Wave10BlenderAction_VisualScriptPublicSdkLifecycle)
{
    Wave10Action::CheckModuleBoundary(Wave10Action::Kits[6]);
}

TEST(Wave10BlenderAction_ShowcaseStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[0]);
}
TEST(Wave10BlenderAction_FPSStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[1]);
}
TEST(Wave10BlenderAction_MMOFPSStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[2]);
}
TEST(Wave10BlenderAction_RTSStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[3]);
}
TEST(Wave10BlenderAction_RacingStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[4]);
}
TEST(Wave10BlenderAction_PlatformerStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[5]);
}
TEST(Wave10BlenderAction_VisualScriptStaging)
{
    Wave10Action::CheckStaging(Wave10Action::Kits[6]);
}

TEST(Wave10BlenderAction_InstalledFpsOptionalShotgunGuard)
{
    const auto source = Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGameFPS/Source/Game/Player.cpp");
    const auto model = source.find("Models/shotgun.obj");
    ASSERT_TRUE(model != std::string::npos);
    const auto status = source.find("std::filesystem::status(shotgunPath, shotgunEc)", model);
    const auto exists = source.find("std::filesystem::exists(shotgunStatus)", model);
    const auto regular = source.find("std::filesystem::is_regular_file(shotgunStatus)", model);
    ASSERT_TRUE(status < exists && exists < regular);
    const auto load = source.find("m_shotgunModel->LoadObj(shotgunPath", model);
    ASSERT_TRUE(load != std::string::npos);
    EXPECT_TRUE(regular < load);
}

TEST(Wave10BlenderAction_TerrafrontNonceOwnershipSymmetry)
{
    const auto source =
        Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h");
    EXPECT_TRUE(source.find("WorldAttachOwnerProbe(") != std::string::npos);
    EXPECT_TRUE(source.find("WorldDestroyOwnedByNonce(") != std::string::npos);
    EXPECT_TRUE(source.find("WorldIsOwnedByNonce(") != std::string::npos);
    EXPECT_TRUE(source.find("WorldCreateLifetimeToken(") != std::string::npos);
    EXPECT_TRUE(source.find("WorldHasForeignMainCamera(") != std::string::npos);
    EXPECT_TRUE(source.find("m_showcaseWorldAlive && *m_showcaseWorldAlive") != std::string::npos);
    EXPECT_TRUE(source.find("m_entities.clear()") != std::string::npos);
    EXPECT_TRUE(source.find("m_showcaseNonce = 0") != std::string::npos);
}

TEST(Wave10BlenderAction_TerrafrontContentRemainsFailClosed)
{
    const auto source = Wave10Action::ModuleSources(Wave10Action::Kits[2]);
    EXPECT_TRUE(source.find("HasTerrafrontContent") != std::string::npos);
    EXPECT_TRUE(source.find("TFAssetPaths.h") != std::string::npos);
    EXPECT_TRUE(source.find("if (!hasLocalPlayer || !engine || engine->IsHeadless())") != std::string::npos);
}

TEST(Wave10BlenderAction_FrameDeltaHasFiniteUpperBound)
{
    for (const auto& kit : Wave10Action::Kits)
    {
        const auto source = Wave10Action::ModuleSources(kit);
        if (std::string_view(kit.category) == "VisualScript")
        {
            EXPECT_TRUE(source.find("SanitizeDeltaTime(float deltaTime)") != std::string::npos);
            EXPECT_TRUE(source.find("(std::min)(deltaTime, 0.1f)") != std::string::npos);
        }
        else
        {
            EXPECT_TRUE(source.find("kMaxFrameDeltaSeconds = 0.25f") != std::string::npos);
        }
        EXPECT_TRUE(source.find("std::isfinite(") != std::string::npos);
        EXPECT_TRUE(source.find("(std::min)(") != std::string::npos);
    }
}

TEST(Wave10BlenderAction_ShowcaseHeroAndGalleryReachLiveScene)
{
    const auto source =
        Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGame/Source/Core/GameplayShowcase.cpp");
    EXPECT_TRUE(source.find("solar_trophy.obj") != std::string::npos);
    EXPECT_TRUE(source.find("gallery_frame.obj") != std::string::npos);
    EXPECT_TRUE(source.find("m_stageEntities.clear()") != std::string::npos);
    EXPECT_TRUE(source.find("GetOwnedWorld()") != std::string::npos);
}

TEST(Wave10BlenderAction_VisualScriptLogicReachesLiveScene)
{
    const auto source = Wave10Action::Read(Wave10Action::Root() /
                                           "GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.cpp");
    EXPECT_TRUE(source.find("logic_gate.obj") != std::string::npos);
    EXPECT_TRUE(source.find("energy_node.obj") != std::string::npos);
    EXPECT_TRUE(source.find("DestroyEntities()") != std::string::npos);
    EXPECT_TRUE(source.find("WorldEnsureMainCamera(") != std::string::npos);
}

TEST(Wave10BlenderAction_GalleryCameraHasFiniteAuthoredPose)
{
    const auto source =
        Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGame/Source/Core/GameplayShowcase.cpp");
    Wave10Action::CheckLiteralCameraArray(source, "cameraPosition[3]");
    Wave10Action::CheckLiteralCameraArray(source, "cameraRotation[3]");
    EXPECT_TRUE(source.find("std::find(previousCameras.begin(), previousCameras.end(), camera)") != std::string::npos);
}

TEST(Wave10BlenderAction_VisualScriptCameraHasFiniteAuthoredPose)
{
    const auto source = Wave10Action::Read(Wave10Action::Root() /
                                           "GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.cpp");
    Wave10Action::CheckLiteralCameraArray(source, "cameraPosition[3]");
    Wave10Action::CheckLiteralCameraArray(source, "cameraRotation[3]");
    EXPECT_TRUE(source.find("std::find(previousCameras.begin(), previousCameras.end(), camera)") != std::string::npos);
}

TEST(Wave10BlenderAction_TerrafrontCameraReducesExtremeTimeBeforeFloatConversion)
{
    using namespace Terrafront::OutpostShowcaseDetail;
    for (double t : {0.0, 0.016, -1.0, 9999999.0, (std::numeric_limits<double>::max)(),
                     std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
    {
        const auto pose = Overview(t, 24.0f);
        const auto angles = LookAt(pose.eyeX, pose.eyeY, pose.eyeZ, pose.targetX, pose.targetY, pose.targetZ);
        EXPECT_TRUE(std::isfinite(angles.pitch) && std::isfinite(angles.yaw));
        EXPECT_TRUE(angles.pitch > 10 && angles.pitch < 25);
        EXPECT_TRUE(angles.yaw > 15 && angles.yaw < 30);
        EXPECT_TRUE(pose.eyeX >= 225 && pose.eyeX <= 233);
        EXPECT_TRUE(pose.eyeY > 49 && pose.eyeY < 51);
        EXPECT_TRUE(pose.eyeZ >= 3774 && pose.eyeZ <= 3778);
    }
}

TEST(Wave10BlenderAction_TerrafrontVerticalCameraHasDefinedYaw)
{
    const auto down = Terrafront::OutpostShowcaseDetail::LookAt(7, 12, 4, 7, 3, 4);
    const auto up = Terrafront::OutpostShowcaseDetail::LookAt(7, 3, 4, 7, 12, 4);
    EXPECT_TRUE(down.yaw == 0 && up.yaw == 0);
    EXPECT_TRUE(std::abs(down.pitch - 90.0f) < 0.001f);
    EXPECT_TRUE(std::abs(up.pitch + 90.0f) < 0.001f);
}

TEST(Wave10BlenderAction_ShowcaseDeltaRejectsNonFiniteAndBoundsHitches)
{
    EXPECT_TRUE(ShowcaseFrame::Seconds(std::numeric_limits<float>::infinity()) == 0.0f);
    EXPECT_TRUE(ShowcaseFrame::Seconds(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    EXPECT_TRUE(ShowcaseFrame::Seconds(-0.1f) == 0.0f);
    EXPECT_TRUE(ShowcaseFrame::Seconds(0.016f) == 0.016f);
    EXPECT_TRUE(ShowcaseFrame::Seconds((std::numeric_limits<float>::max)()) == 0.25f);
}

TEST(Wave10BlenderAction_ShowcaseResizeRecoversAfterMinimize)
{
    EXPECT_TRUE(!ShowcaseFrame::Drawable(0, 0));
    EXPECT_TRUE(!ShowcaseFrame::Drawable(0, 720));
    EXPECT_TRUE(!ShowcaseFrame::Drawable(1280, -1));
    EXPECT_TRUE(ShowcaseFrame::Drawable(1280, 720));
}

TEST(Wave10BlenderAction_RacingCameraRetainsBoundedLensAndOwnedTeardown)
{
    const auto source =
        Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.cpp");
    EXPECT_TRUE(source.find("std::clamp(m_state.fov, 10.0f, 170.0f)") != std::string::npos);
    EXPECT_TRUE(source.find("!std::isfinite(m_state.fov)") != std::string::npos);
    EXPECT_TRUE(source.find("!std::isfinite(heading)") != std::string::npos);
    EXPECT_TRUE(source.find("std::isfinite(") != std::string::npos);
    EXPECT_TRUE(source.find("WorldGetCameraEntities(*world)") != std::string::npos);
    EXPECT_TRUE(source.find("DestroyWorldCameraEntity()") != std::string::npos);
    EXPECT_TRUE(source.find("CloseSession(m_cameraSession)") != std::string::npos);
}

TEST(Wave10BlenderAction_RacingVistaStagesGridAndApex)
{
    const auto source =
        Wave10Action::Read(Wave10Action::Root() / "GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.cpp");
    for (const auto* name : {"Track_Grandstand", "Track_ApexTyreWall", "Track_PitDisplayCar", "Track_StartGantry"})
    {
        EXPECT_TRUE(source.find(name) != std::string::npos);
    }
}

TEST(Wave10BlenderAction_PlatformerVistaPreservesColliderOrderAndSessionTeardown)
{
    const auto source = Wave10Action::Read(Wave10Action::Root() /
                                           "GameModules/SparkGamePlatformer/Source/Core/PlatformerLevelFlow.cpp");
    const auto colliders = source.find("m_level.GetActiveColliders()");
    const auto islands = source.find("Platformer_SkyIsland");
    ASSERT_TRUE(colliders != std::string::npos && islands != std::string::npos);
    EXPECT_TRUE(colliders < islands);
    for (const auto* name : {"Platformer_SkyGem", "Platformer_SkySpring", "Platformer_CheckpointBeacon",
                             "Platformer_GoalArch", "DestroyOwnedEntity(", "CloseSession("})
    {
        EXPECT_TRUE(source.find(name) != std::string::npos);
    }
}

TEST(Wave10BlenderAction_TerrafrontCameraRecoversAfterHostRemovalAndYieldsToLaterHost)
{
    ::World world;
    Wave10Action::ShowcaseContext context(world);
    Terrafront::TFOutpostShowcase showcase;
    const EntityID firstHost = world.CreateEntity("Wave10FirstHostCamera");
    world.AddComponent<Transform>(firstHost, Transform{{11.0f, 22.0f, 33.0f}, {}, {1.0f, 1.0f, 1.0f}});
    world.AddComponent<Camera>(firstHost, Camera{75.0f, 0.1f, 5000.0f, true});
    const auto countMainCameras = [&world]()
    {
        size_t count = 0;
        const auto cameras = world.GetRegistry().view<Camera>();
        for (const auto entity : cameras)
        {
            if (cameras.get<Camera>(entity).isMainCamera)
            {
                ++count;
            }
        }
        return count;
    };

    showcase.Sync(&context, true, 0.0);
    ASSERT_TRUE(showcase.IsBuilt());
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
    EXPECT_EQ(countMainCameras(), static_cast<size_t>(1));
    const size_t initialCount = world.GetEntityCount();
    EntityID stableProp = entt::null;
    for (const auto entity : world.GetEntitiesWith<MeshRenderer>())
    {
        stableProp = entity;
        break;
    }
    ASSERT_TRUE(world.GetRegistry().valid(stableProp));
    showcase.Sync(&context, true, 1.0);
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    ASSERT_TRUE(world.GetComponent<Camera>(firstHost) != nullptr);
    ASSERT_TRUE(world.GetComponent<Transform>(firstHost) != nullptr);
    EXPECT_TRUE(world.GetComponent<Camera>(firstHost)->isMainCamera);
    EXPECT_NEAR(world.GetComponent<Camera>(firstHost)->fov, 75.0f, 1.0e-4f);
    EXPECT_NEAR(world.GetComponent<Transform>(firstHost)->position.x, 11.0f, 1.0e-4f);

    world.DestroyEntity(firstHost);
    showcase.Sync(&context, true, 2.0);
    ASSERT_TRUE(showcase.CameraEntity() != UINT32_MAX);
    const EntityID replacement = static_cast<EntityID>(showcase.CameraEntity());
    const Camera* replacementCamera = world.GetComponent<Camera>(replacement);
    ASSERT_TRUE(replacementCamera != nullptr);
    EXPECT_NEAR(replacementCamera->fov, 60.0f, 1.0e-4f);
    EXPECT_TRUE(replacementCamera->isMainCamera);
    EXPECT_EQ(countMainCameras(), static_cast<size_t>(1));
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    showcase.Sync(&context, true, 3.0);
    EXPECT_TRUE(world.GetRegistry().valid(stableProp));
    EXPECT_EQ(showcase.CameraEntity(), static_cast<uint32_t>(replacement));
    EXPECT_EQ(world.GetEntityCount(), initialCount);

    const EntityID laterHost = world.CreateEntity("Wave10LaterHostCamera");
    world.AddComponent<Transform>(laterHost, Transform{{44.0f, 55.0f, 66.0f}, {}, {1.0f, 1.0f, 1.0f}});
    world.AddComponent<Camera>(laterHost, Camera{72.0f, 0.1f, 5000.0f, true});
    showcase.Sync(&context, true, 4.0);
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
    EXPECT_FALSE(world.GetRegistry().valid(replacement));
    EXPECT_EQ(countMainCameras(), static_cast<size_t>(1));
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    ASSERT_TRUE(world.GetComponent<Camera>(laterHost) != nullptr);
    ASSERT_TRUE(world.GetComponent<Transform>(laterHost) != nullptr);
    EXPECT_TRUE(world.GetComponent<Camera>(laterHost)->isMainCamera);
    EXPECT_NEAR(world.GetComponent<Camera>(laterHost)->fov, 72.0f, 1.0e-4f);
    EXPECT_NEAR(world.GetComponent<Transform>(laterHost)->position.x, 44.0f, 1.0e-4f);
    showcase.Sync(&context, true, 5.0);
    EXPECT_TRUE(world.GetRegistry().valid(stableProp));
    EXPECT_EQ(world.GetEntityCount(), initialCount);
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);

    showcase.Clear(&context);
    EXPECT_EQ(world.GetEntityCount(), static_cast<size_t>(1));
    EXPECT_TRUE(world.GetRegistry().valid(laterHost));
    EXPECT_EQ(countMainCameras(), static_cast<size_t>(1));
}

TEST(Wave10BlenderAction_TerrafrontApproachStaysInFrameAt720p)
{
    using namespace Terrafront::OutpostShowcaseDetail;
    EXPECT_NEAR(OverviewFov, 60.0f, 1.0e-4f);
    constexpr float toRadians = 0.01745329252f;
    const float focalLength = 360.0f / std::tan(OverviewFov * 0.5f * toRadians);
    // Sweep a full pan cycle. Check the low, near corners of the west wall and east gate.
    for (int sample = 0; sample <= 160; ++sample)
    {
        const auto pose = Overview(sample * 0.5, 24.0f);
        const auto angles = LookAt(pose.eyeX, pose.eyeY, pose.eyeZ, pose.targetX, pose.targetY, pose.targetZ);
        const float yaw = angles.yaw * toRadians;
        const float pitch = angles.pitch * toRadians;
        for (float x : {226.9f, 256.9f})
        {
            const float dx = x - pose.eyeX;
            const float dy = 24.0f - pose.eyeY;
            const float dz = PerimeterZ - 0.75f - pose.eyeZ;
            const float ahead = dx * std::sin(yaw) + dz * std::cos(yaw);
            const float depth = ahead * std::cos(pitch) - dy * std::sin(pitch);
            ASSERT_TRUE(depth > 0.3f);
            const float u = 640 + focalLength * (dx * std::cos(yaw) - dz * std::sin(yaw)) / depth;
            const float v = 360 - focalLength * (ahead * std::sin(pitch) + dy * std::cos(pitch)) / depth;
            EXPECT_TRUE(u > 16 && u < 1264);
            EXPECT_TRUE(v > 16 && v < 704);
        }
    }
}
