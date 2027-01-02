// Production files and direct SDK module lifecycles. No renderer, network or writable project is needed.
#include "TestFramework.h"
#include "../Templates/Blank3D/Source/GameModule.h"
#include "../Templates/EmptyProject/Source/GameModule.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"
#include "../Templates/RPGStarter/Source/GameModule.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include <Spark/StringUtils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    const fs::path root = SPARK_TEST_SOURCE_DIR;
    const fs::path audio = root / "Assets/Audio";
    constexpr std::array templates = {
        "Blank3D",          "Cinematic",     "EmptyProject", "FPSStarter",         "MMOStarter",
        "MultiplayerArena", "PlatformerKit", "RPGStarter",   "ThirdPersonStarter", "TopDownStarter"};

    std::string Read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("Missing fixture " + path.string());
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    uint32_t Integer(const std::string& bytes, size_t pos, unsigned count, bool bigEndian = false)
    {
        uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            const auto byte = static_cast<unsigned char>(bytes.at(pos + (bigEndian ? i : count - i - 1)));
            value = (value << 8) | byte;
        }
        return value;
    }

    void CheckPng(const std::string& path, unsigned width, unsigned height)
    {
        const auto image = Read(root / "Assets/Textures" / path);
        ASSERT_TRUE(image.size() >= 57);
        EXPECT_EQ(image.substr(0, 8), std::string("\x89PNG\r\n\x1a\n"));
        EXPECT_EQ(Integer(image, 8, 4, true), 13u);
        EXPECT_EQ(image.substr(12, 4), std::string("IHDR"));
        EXPECT_EQ(Integer(image, 16, 4, true), width);
        EXPECT_EQ(Integer(image, 20, 4, true), height);
        EXPECT_EQ(Integer(image, 24, 2, true), 0x0806u); // 8-bit RGBA
        EXPECT_NE(image.find("IDAT"), std::string::npos);
        EXPECT_EQ(image.substr(image.size() - 8, 4), std::string("IEND"));
    }

    enum class Cue
    {
        Effect,
        Loop,
        Stinger,
        Ambience
    };

    void CheckWave(const fs::path& path, Cue cue)
    {
        const auto bytes = Read(path);
        ASSERT_TRUE(bytes.size() >= 48);
        EXPECT_EQ(bytes.substr(0, 4), std::string("RIFF"));
        EXPECT_EQ(Integer(bytes, 4, 4), bytes.size() - 8);
        EXPECT_EQ(bytes.substr(8, 8), std::string("WAVEfmt "));
        EXPECT_EQ(Integer(bytes, 16, 4), 16u);
        EXPECT_EQ(Integer(bytes, 20, 2), 1u);
        EXPECT_EQ(Integer(bytes, 22, 2), 1u);
        const auto rate = Integer(bytes, 24, 4);
        ASSERT_TRUE(rate == 22050 || rate == 44100);
        EXPECT_EQ(Integer(bytes, 28, 4), rate * 2);
        EXPECT_EQ(Integer(bytes, 32, 2), 2u);
        EXPECT_EQ(Integer(bytes, 34, 2), 16u);
        EXPECT_EQ(bytes.substr(36, 4), std::string("data"));
        EXPECT_EQ(Integer(bytes, 40, 4), bytes.size() - 44);
        ASSERT_TRUE(bytes.size() % 2 == 0);
        auto sample = [&](size_t offset) { return static_cast<int>(static_cast<int16_t>(Integer(bytes, offset, 2))); };
        int peak = 0;
        for (size_t pos = 44; pos < bytes.size(); pos += 2)
            peak = std::max(peak, std::abs(sample(pos)));
        EXPECT_TRUE(peak > 0 && peak < 32767);
        const int first = sample(44);
        const int last = sample(bytes.size() - 2);
        const auto frames = (bytes.size() - 44) / 2;
        if (cue == Cue::Loop || cue == Cue::Stinger)
        {
            EXPECT_EQ(rate, 22050u);
            EXPECT_TRUE(peak > 8000);
        }
        if (cue == Cue::Loop)
            EXPECT_TRUE(frames >= 8 * rate && frames <= 16 * rate);
        if (cue == Cue::Loop || cue == Cue::Ambience)
            EXPECT_TRUE(std::abs(first - last) <= 1024);
        else
        {
            EXPECT_EQ(first, 0);
            EXPECT_EQ(last, 0);
            EXPECT_TRUE(frames < 4 * rate);
        }
    }

    void CheckModule(const char* module, std::initializer_list<const char*> loops,
                     std::initializer_list<const char*> stingers)
    {
        const auto folder = audio / module / "Music";
        for (const char* stem : loops)
            CheckWave(folder / (std::string(stem) + ".wav"), Cue::Loop);
        for (const char* stem : stingers)
            CheckWave(folder / (std::string(stem) + ".wav"), Cue::Stinger);
    }

    // These generated assets use a deliberately small JSON subset (plain strings,
    // finite decimal numbers, booleans, arrays and objects). Reject duplicate keys,
    // malformed separators, trailing bytes and unsupported values.
    struct Json
    {
        char kind{};
        std::string text;
        double number{};
        std::map<std::string, Json> object;
        std::vector<Json> array;

        const Json& operator[](const char* key) const { return object.at(key); }

        static Json Parse(std::string_view& input, unsigned depth = 0)
        {
            auto skip = [&] { input.remove_prefix(std::min(input.size(), input.find_first_not_of(" \t\r\n"))); };
            auto take = [&](char token)
            {
                skip();
                if (!input.starts_with(token))
                    return false;
                input.remove_prefix(1);
                return true;
            };
            auto require = [](bool valid)
            {
                if (!valid)
                    throw std::runtime_error("Invalid generated JSON");
            };
            auto string = [&]
            {
                require(take('"'));
                const auto end = input.find('"');
                require(end != input.npos);
                const std::string value(input.substr(0, end));
                for (unsigned char ch : value)
                    require(ch >= 32 && ch != '\\');
                input.remove_prefix(end + 1);
                return value;
            };
            skip();
            require(!input.empty() && depth < 32);
            Json result;
            result.kind = input.front();
            if (take('{'))
            {
                if (!take('}'))
                {
                    do
                    {
                        const auto key = string();
                        require(take(':'));
                        require(result.object.emplace(key, Parse(input, depth + 1)).second);
                    } while (take(','));
                    require(take('}'));
                }
            }
            else if (take('['))
            {
                if (!take(']'))
                {
                    do
                    {
                        result.array.push_back(Parse(input, depth + 1));
                    } while (take(','));
                    require(take(']'));
                }
            }
            else if (input.starts_with('"'))
                result.text = string();
            else if (input.starts_with("true") || input.starts_with("false"))
                input.remove_prefix(input.front() == 't' ? 4 : 5);
            else
            {
                const char* start = input.data();
                if (input.starts_with('-'))
                    input.remove_prefix(1);
                auto digits = [&]
                {
                    const auto size = std::min(input.find_first_not_of("0123456789"), input.size());
                    require(size > 0);
                    input.remove_prefix(size);
                    return size;
                };
                const bool zero = input.starts_with('0');
                require(digits() == 1 || !zero);
                if (input.starts_with('.'))
                {
                    input.remove_prefix(1);
                    digits();
                }
                const auto parsed =
                    Spark::StringUtils::ParseFloatingExact<double>(std::string_view(start, input.data()));
                require(parsed && std::isfinite(*parsed));
                result.number = *parsed;
                result.kind = '#';
            }
            skip();
            require(depth != 0 || input.empty());
            return result;
        }

        static Json Load(const fs::path& path)
        {
            const auto bytes = Read(path);
            std::string_view input(bytes);
            return Parse(input);
        }
    };

    void CheckMaterials(std::initializer_list<const char*> names)
    {
        for (const char* name : names)
        {
            const auto path = root / "Assets/Materials" / (std::string(name) + ".json");
            const auto material = Json::Load(path);
            EXPECT_EQ(material["name"].text, path.stem().string());
            EXPECT_EQ(material["shader"].text, std::string("PBR"));
            for (auto key : {"roughness", "metallic", "ao"})
            {
                EXPECT_EQ(material[key].kind, '#');
                EXPECT_TRUE(material[key].number >= 0 && material[key].number <= 1);
            }
            for (auto key : {"albedo", "normal"})
            {
                const auto& texture = material[key].text;
                ASSERT_TRUE(texture.starts_with("Textures/") && texture.find("..") == std::string::npos);
                EXPECT_TRUE(fs::is_regular_file(root / "Assets" / texture));
            }
        }
    }

    Json Manifest()
    {
        return Json::Load(root / "Assets/Models/Generated/starter_assets_manifest.json");
    }

    // OnLoad(nullptr) exercises the actual game rules without opening a scene.
    template <class Module> void ExerciseLifecycle(Module& module, const char* name)
    {
        EXPECT_EQ(std::string(module.GetModuleInfo().name), std::string(name));
        EXPECT_EQ(module.GetModuleInfo().sdkVersion, 17u);
        ASSERT_TRUE(module.OnLoad(nullptr));
        const auto initial = module.FormatHudSummary();
        EXPECT_FALSE(initial.empty());
        for (const float dt :
             {std::numeric_limits<float>::quiet_NaN(), -1.0f, 0.0f, std::numeric_limits<float>::infinity()})
        {
            module.OnUpdate(dt);
            EXPECT_EQ(module.FormatHudSummary(), initial);
        }
        module.OnResize(0, 0);
        module.OnResize(-640, 480);
        module.OnResize(640, -480);
        module.OnResize(1280, 720);
        EXPECT_EQ(module.FormatHudSummary(), initial);
        module.ToggleControlsLegend();
        EXPECT_FALSE(module.IsControlsLegendVisible());
        module.OnUpdate(10.0f);
        module.OnUnload();
        module.OnUnload();
        ASSERT_TRUE(module.OnLoad(nullptr));
        EXPECT_TRUE(module.IsControlsLegendVisible());
        EXPECT_EQ(module.FormatHudSummary(), initial);
    }
} // namespace

TEST(Wave10AssetsTemplates_IdentityPngHeaders)
{
    for (auto name : {"white", "black", "normal_flat"})
        CheckPng(std::string("Default/") + name + ".png", 4, 4);
    for (auto name : {"checkerboard", "grid", "uv_test", "noise"})
        CheckPng(std::string("Default/") + name + ".png", 64, 64);
}

TEST(Wave10AssetsTemplates_TerrainTiles)
{
    // level1.scene uses Terrain_Dirt for the arena floor. Its CPU reference samples a uniform tile.
    CheckPng("Terrain/dirt.png", 32, 32);
    for (auto name : {"grass", "rock", "snow", "sand", "grass_diffuse", "rock_diffuse", "sand_diffuse"})
    {
        CheckPng(std::string("Terrain/") + name + ".png", 256, 256);
    }
}

TEST(Wave10AssetsTemplates_ArchitecturalMaps)
{
    for (auto name : {"concrete_diffuse", "concrete_normal", "metal_diffuse", "wood_diffuse"})
    {
        CheckPng(std::string(name) + ".png", 32, 32);
    }
}

TEST(Wave10AssetsTemplates_MasonryPairs)
{
    for (auto name : {"stone", "dungeon_stone", "cobblestone"})
    {
        const auto stem = std::string("MMO/") + name;
        CheckPng(stem + "_diffuse.png", 256, 256);
        CheckPng(stem + "_normal.png", 256, 256);
        EXPECT_TRUE(Read(root / "Assets/Textures" / (stem + "_normal.png")) !=
                    Read(root / "Assets/Textures" / (stem + "_diffuse.png")));
    }
}

TEST(Wave10AssetsTemplates_FoliageAndCloth)
{
    for (auto name : {"foliage", "fabric", "npc_guard"})
        CheckPng(std::string("MMO/") + name + "_diffuse.png", 256, 256);
}

TEST(Wave10AssetsTemplates_DecalMaps)
{
    for (auto name : {"bullet_hole", "bullet_hole_normal", "blood_splatter", "scorch_mark"})
        CheckPng(std::string("Decals/") + name + ".png", 128, 128);
}

TEST(Wave10AssetsTemplates_SkyAndLoadingPanoramas)
{
    CheckPng("Sky/sky_gradient.png", 512, 256);
    CheckPng("loading_bg.png", 1024, 512);
}

TEST(Wave10AssetsTemplates_DefaultPbrMaterials)
{
    CheckMaterials({"Default", "Concrete", "Metal", "Wood", "Terrain_Dirt", "Terrain_Grass", "Arena_CenterBuilding"});
}

TEST(Wave10AssetsTemplates_MmoPbrMaterials)
{
    CheckMaterials({"MMO/ArenaSand", "MMO/Cobblestone", "MMO/DungeonStone", "MMO/Stone", "MMO/Fabric", "MMO/NPC_Guard",
                    "MMO/Foliage", "MMO/Rock"});
}

TEST(Wave10AssetsTemplates_PlatformerCues)
{
    CheckModule("Platformer", {"world_1_theme", "world_2_theme", "boss_theme"}, {"victory_jingle", "game_over"});
}

TEST(Wave10AssetsTemplates_RacingCues)
{
    CheckModule("Racing", {"racing_menu", "race_track_01", "race_track_02", "final_lap"},
                {"countdown", "defeat", "victory"});
}

TEST(Wave10AssetsTemplates_RpgCues)
{
    CheckModule("RPG", {"rpg_village", "rpg_forest", "rpg_dungeon", "rpg_boss"}, {"rpg_victory"});
}

TEST(Wave10AssetsTemplates_RtsCues)
{
    CheckModule("RTS", {"faction_1_theme", "faction_2_theme", "faction_3_theme", "battle_music"},
                {"defeat", "victory"});
}

TEST(Wave10AssetsTemplates_OpenWorldLoops)
{
    CheckModule("OpenWorld",
                {"ow_meadow_dawn", "ow_forest", "ow_mountain", "ow_desert", "ow_tundra", "ow_coast", "ow_combat",
                 "ow_dragon", "ow_village"},
                {});
}

TEST(Wave10AssetsTemplates_DefaultSounds)
{
    CheckWave(audio / "music_combat.wav", Cue::Loop);
    CheckWave(audio / "ambient_wind.wav", Cue::Ambience);
    for (auto name : {"gunshot", "reload", "explosion", "footstep", "hit_marker", "ui_click", "ui_hover", "pickup",
                      "jump", "land", "damage", "death"})
        CheckWave(audio / (std::string(name) + ".wav"), Cue::Effect);
}

TEST(Wave10AssetsTemplates_MmoSounds)
{
    size_t count = 0;
    for (const auto& file : fs::directory_iterator(audio / "MMO"))
    {
        if (file.path().extension() != ".wav")
            continue;
        const auto stem = file.path().stem().string();
        const bool loop = stem.starts_with("music_") && stem != "music_victory";
        CheckWave(file.path(), loop ? Cue::Loop : stem.starts_with("ambient_") ? Cue::Ambience : Cue::Effect);
        ++count;
    }
    EXPECT_EQ(count, 32u);
}

TEST(Wave10AssetsTemplates_StarterManifest)
{
    const auto manifest = Manifest();
    EXPECT_EQ(manifest["schema"].number, 1.0);
    EXPECT_EQ(manifest["unit"].text, std::string("meter"));
    EXPECT_EQ(manifest["assets"].array.size(), 73u);
    std::set<std::string> paths;
    for (const auto& model : manifest["assets"].array)
    {
        const auto& path = model["path"].text;
        EXPECT_TRUE(path.ends_with(".obj"));
        EXPECT_TRUE(paths.insert(path).second);
        for (auto key : {"sha256", "mtlSha256"})
        {
            const auto& digest = model[key].text;
            EXPECT_EQ(digest.size(), 64u);
            EXPECT_EQ(digest.find_first_not_of("0123456789abcdef"), std::string::npos);
        }
        const auto& minimum = model["bounds"]["min"].array;
        const auto& maximum = model["bounds"]["max"].array;
        ASSERT_EQ(minimum.size(), 3u);
        ASSERT_EQ(maximum.size(), 3u);
        EXPECT_TRUE(std::abs(minimum[1].number) <= .005);
        for (int axis = 0; axis < 3; ++axis)
            EXPECT_TRUE(minimum[axis].number < maximum[axis].number);
    }
}

TEST(Wave10AssetsTemplates_StarterMaterialLibraries)
{
    const auto manifest = Manifest();
    size_t checked = 0;
    for (const auto& model : manifest["assets"].array)
    {
        const auto& name = model["path"].text;
        if (name == "Assets/Models/Wall.obj") // outside this shard's primitive set
            continue;
        ASSERT_TRUE(name.starts_with("Templates/") || name.starts_with("Assets/Models/"));
        ASSERT_TRUE(name.find("..") == std::string::npos);
        auto path = root / name;
        std::istringstream mesh(Read(path));
        path.replace_extension(".mtl");
        std::istringstream library(Read(path));
        std::set<std::string> materials;
        std::string line;
        while (std::getline(library, line))
            if (line.starts_with("newmtl "))
                materials.insert(line.substr(7));
        bool paired = false, selected = false;
        unsigned faces = 0;
        while (std::getline(mesh, line))
        {
            if (line.starts_with("mtllib "))
                paired = line.substr(7) == path.filename().string();
            else if (line.starts_with("usemtl "))
            {
                selected = materials.contains(line.substr(7));
                ASSERT_TRUE(selected);
            }
            else if (line.starts_with("f "))
            {
                if (!paired || !selected || std::count(line.begin(), line.end(), '/') != 6)
                    throw std::runtime_error("Missing material or malformed triangle in " + name);
                ++faces;
            }
        }
        EXPECT_TRUE(faces > 0);
        ++checked;
    }
    EXPECT_EQ(checked, 72u);
}

TEST(Wave10AssetsTemplates_StarterLocksAgreeWithBothMeshDigests)
{
    const auto manifest = Manifest();
    const auto lock = Json::Load(root / "Templates/assets.lock.json");
    size_t checked = 0;
    for (const auto& model : manifest["assets"].array)
    {
        const auto& name = model["path"].text;
        if (!name.starts_with("Templates/"))
            continue;
        auto relative = fs::path(name).lexically_relative("Templates");
        const auto& entries = lock["assets"].object;
        EXPECT_EQ(entries.at(relative.generic_string()).text, model["sha256"].text);
        relative.replace_extension(".mtl");
        EXPECT_EQ(entries.at(relative.generic_string()).text, model["mtlSha256"].text);
        ++checked;
    }
    EXPECT_EQ(checked, 31u);
}

TEST(Wave10AssetsTemplates_RegionalGroundSeams)
{
    for (auto region : {"emerald_meadows", "ironwood_forest", "stormcrest_mountains", "ashwind_desert",
                        "frosthollow_tundra", "mistveil_swamp", "sunbreak_coast", "cinderforge_caldera"})
    {
        std::ifstream mesh(root / "Assets/Models/OpenWorld/Ground" / (std::string(region) + "_ground.obj"));
        std::vector<float> heights;
        std::vector<std::string> normals;
        size_t faces = 0;
        std::string line;
        while (std::getline(mesh, line))
        {
            if (line.starts_with("v "))
            {
                float x{}, y{}, z{};
                std::istringstream vertex(line.substr(2));
                ASSERT_TRUE(static_cast<bool>(vertex >> x >> y >> z));
                ASSERT_TRUE(std::isfinite(y));
                heights.push_back(y);
            }
            else if (line.starts_with("vn "))
                normals.push_back(line);
            else if (line.starts_with("f "))
                ++faces;
        }
        constexpr size_t side = 49;
        ASSERT_EQ(heights.size(), side * side);
        ASSERT_EQ(normals.size(), heights.size());
        EXPECT_EQ(faces, 2 * (side - 1) * (side - 1));
        EXPECT_EQ(heights[heights.size() / 2], 0.0f);
        EXPECT_TRUE(*std::ranges::max_element(heights) > *std::ranges::min_element(heights));
        for (size_t i = 0; i < side; ++i)
        {
            EXPECT_EQ(heights[i], heights[side * (side - 1) + i]);
            EXPECT_EQ(heights[i * side], heights[i * side + side - 1]);
            EXPECT_EQ(normals[i], normals[side * (side - 1) + i]);
            EXPECT_EQ(normals[i * side], normals[i * side + side - 1]);
        }
    }
}

TEST(Wave10AssetsTemplates_PublicIncludesOnly)
{
    for (auto name : templates)
    {
        const auto source = root / "Templates" / name / "Source";
        for (auto filename : {"GameModule.h", "GameModule.cpp"})
        {
            std::istringstream file(Read(source / filename));
            std::string line;
            bool publicHeader = false;
            while (std::getline(file, line))
            {
                if (line.find("#include") == std::string::npos)
                    continue;
                std::replace(line.begin(), line.end(), '\\', '/');
                EXPECT_EQ(line.find("SparkEngine/"), std::string::npos);
                EXPECT_EQ(line.find("ThirdParty/"), std::string::npos);
                EXPECT_EQ(line.find("../"), std::string::npos);
                publicHeader |= line.find("<Spark/") != std::string::npos;
            }
            EXPECT_TRUE(publicHeader);
        }
    }
}

TEST(Wave10AssetsTemplates_AuthoredShowcases)
{
    constexpr std::array scenes = {"Default", "Default", "RuntimePreview", "Arena",     "Frontier",
                                   "Arena",   "Level01", "Village",        "Adventure", "Skirmish"};
    static_assert(templates.size() == scenes.size());
    for (size_t i = 0; i < templates.size(); ++i)
    {
        const auto project = root / "Templates" / templates[i];
        const auto scene = Json::Load(project / "Scenes" / (std::string(scenes[i]) + ".sparkscene"));
        unsigned cameras = 0, props = 0;
        for (const auto& entity : scene["entities"].array)
        {
            for (const auto& component : entity["components"].array)
            {
                const auto& type = component["type"].text;
                if (type == "Camera")
                    ++cameras;
                if (type != "MeshRenderer")
                    continue;
                const auto& fields = component["fields"];
                std::istringstream tint(fields["baseColorTint"].text);
                for (unsigned channel = 0; channel < 3; ++channel)
                {
                    if (channel)
                        ASSERT_EQ(tint.get(), static_cast<int>(','));
                    float value{};
                    ASSERT_TRUE(static_cast<bool>(tint >> value));
                    EXPECT_TRUE(value >= 0 && value <= 1);
                }
                EXPECT_EQ(tint.peek(), std::char_traits<char>::eof());
                const auto& mesh = fields["meshPath"].text;
                if (mesh.starts_with("Assets/Models/"))
                    EXPECT_TRUE(fs::is_regular_file(project / mesh));
                ++props;
            }
        }
        EXPECT_TRUE(cameras > 0 && props > 0);
    }
}

TEST(Wave10AssetsTemplates_Blank3DCameraAndClock)
{
    Blank3DModule module;
    ExerciseLifecycle(module, "Blank3D");
    const auto initial = module.GetCameraState();
    module.Move(1, 0, 0, .2f);
    EXPECT_NE(module.GetCameraState().z, initial.z);
    module.OnUpdate(10);
    EXPECT_EQ(module.GetElapsedSeconds(), .25f);
    EXPECT_EQ(module.GetFrameCount(), 1u);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetCameraState().z, initial.z);
    EXPECT_EQ(module.GetFrameCount(), 0u);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_EmptyPreviewPause)
{
    EmptyProjectModule module;
    ExerciseLifecycle(module, "EmptyProject");
    module.OnUpdate(10);
    EXPECT_EQ(module.GetElapsedSeconds(), .25f);
    module.OnPause();
    module.OnUpdate(.125f);
    EXPECT_EQ(module.GetUpdateCount(), 1u);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.IsPaused());
    EXPECT_EQ(module.GetUpdateCount(), 0u);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_FpsJumpAndReload)
{
    FPSStarterModule module;
    ExerciseLifecycle(module, "FPSStarter");
    ASSERT_TRUE(module.TryFire());
    ASSERT_TRUE(module.BeginReload());
    ASSERT_TRUE(module.TryJump());
    const auto remaining = module.GetReloadRemaining();
    module.OnUpdate(std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(module.GetReloadRemaining(), remaining);
    module.OnUpdate(10);
    EXPECT_TRUE(module.GetVerticalOffset() > 0);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetVerticalOffset(), 0.0f);
    EXPECT_EQ(module.GetWeaponState().magazine, 8u);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_MmoSessionAndChat)
{
    MMOStarterModule module;
    ExerciseLifecycle(module, "MMOStarter");
    ASSERT_TRUE(module.StartLocalSession());
    ASSERT_TRUE(module.CreateCharacter("Lin"));
    ASSERT_TRUE(module.SubmitChat("Hello"));
    module.OnUpdate(-1);
    EXPECT_FALSE(module.GetChatLog().empty());
    module.OnUnload();
    EXPECT_TRUE(module.GetChatLog().empty());
    EXPECT_EQ(module.GetOnlinePlayerCount(), 0u);
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.GetState().characterCreated);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_ArenaRoster)
{
    MultiplayerArenaModule module;
    ExerciseLifecycle(module, "MultiplayerArena");
    ASSERT_TRUE(module.AddPlayer(1, "One", static_cast<uint8_t>(ArenaTeam::Cyan)));
    ASSERT_TRUE(module.AddPlayer(2, "Two", static_cast<uint8_t>(ArenaTeam::Magenta)));
    ASSERT_TRUE(module.SetReady(1, true));
    ASSERT_TRUE(module.SetReady(2, true));
    module.OnUpdate(.016f);
    const auto countdown = module.GetMatchState().countdownTimer;
    module.OnUpdate(std::numeric_limits<float>::infinity());
    EXPECT_EQ(module.GetMatchState().countdownTimer, countdown);
    module.OnUnload();
    EXPECT_TRUE(module.GetPlayers().empty());
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.GetMatchState().phase == MatchPhase::Lobby);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_PlatformerAccumulator)
{
    PlatformerKitModule module;
    ExerciseLifecycle(module, "PlatformerKit");
    ASSERT_TRUE(module.Jump());
    ASSERT_TRUE(module.CollectCoin(0));
    module.OnUpdate(10);
    EXPECT_TRUE(module.GetState().elapsedSeconds > 0 && module.GetState().elapsedSeconds <= .25001f);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetState().jumpsUsed, 0u);
    EXPECT_EQ(module.GetState().coins, 0u);
    EXPECT_TRUE(module.CollectCoin(0));
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_RpgHealthAndDialogue)
{
    RPGStarterModule module;
    ExerciseLifecycle(module, "RPGStarter");
    module.DamageHero(20);
    module.TalkToElder();
    EXPECT_EQ(module.GetState().health, 80.0f);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetState().health, 100.0f);
    EXPECT_FALSE(module.GetState().dialogueOpen);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_ThirdPersonJump)
{
    ThirdPersonStarterModule module;
    ExerciseLifecycle(module, "ThirdPersonStarter");
    ASSERT_TRUE(module.Jump());
    module.OnUpdate(10);
    EXPECT_EQ(module.GetState().elapsedSeconds, .25f);
    EXPECT_TRUE(module.GetState().y > 0);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.GetState().grounded);
    EXPECT_EQ(module.GetState().verticalVelocity, 0.0f);
    module.OnUnload();
}

TEST(Wave10AssetsTemplates_TopDownDash)
{
    TopDownStarterModule module;
    ExerciseLifecycle(module, "TopDownStarter");
    ASSERT_TRUE(module.TryDash());
    const auto cooldown = module.GetDashCooldown();
    module.OnUpdate(10);
    EXPECT_NEAR(module.GetDashCooldown(), cooldown - .25f, .0001f);
    module.OnUnload();
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetDashCooldown(), 0.0f);
    EXPECT_TRUE(module.TryDash());
    module.OnUnload();
}
