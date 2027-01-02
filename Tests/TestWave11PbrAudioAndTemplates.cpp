// Read the production files. Decode pixels through the engine's strict PNG reader.
#include "TestFramework.h"
#include "Utils/GoldenImagePng.h"
#include <Spark/JsonUtils.h>
#include "../Templates/Blank3D/Source/GameModule.h"
#include "../Templates/EmptyProject/Source/GameModule.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"
#include "../Templates/RPGStarter/Source/GameModule.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    const fs::path root = SPARK_TEST_SOURCE_DIR;
    const fs::path assets = root / "Assets";

    std::string Read(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.good());
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    uint32_t LittleEndian(const std::string& bytes, size_t offset, size_t count = 4)
    {
        uint32_t result = 0;
        for (size_t i = 0; i < count; ++i)
        {
            result |= uint32_t(static_cast<unsigned char>(bytes.at(offset + i))) << (i * 8);
        }
        return result;
    }

    void CheckAsset(const fs::path& project, std::string_view path)
    {
        ASSERT_TRUE(path.starts_with("Assets/") && path.find("..") == path.npos &&
                    path.find_first_of("\\:") == path.npos);
        EXPECT_TRUE(fs::is_regular_file(project / path));
    }

    std::vector<uint8_t> Pixels(const fs::path& path, uint32_t side)
    {
        const auto file = Read(path);
        ASSERT_TRUE(file.size() >= 57);
        EXPECT_EQ(file.substr(0, 8), std::string("\x89PNG\r\n\x1a\n"));
        EXPECT_EQ(file.substr(8, 8), std::string("\0\0\0\rIHDR", 8));
        EXPECT_EQ(file.substr(24, 5), std::string("\x08\x06\0\0\0", 5));
        EXPECT_EQ(file.substr(file.size() - 12), std::string("\0\0\0\0IEND\xAE\x42\x60\x82", 12));
        uint32_t width{}, height{};
        auto rgba = Spark::GoldenPng::ReadRGBA(path, width, height);
        ASSERT_EQ(width, side);
        ASSERT_EQ(height, side);
        ASSERT_EQ(rgba.size(), size_t{4} * side * side);
        return rgba;
    }

    void CheckMap(const std::string& family, std::string_view kind)
    {
        constexpr size_t side = 256;
        const auto pixels = Pixels(assets / "Textures/PBR" / (family + "_" + std::string(kind) + ".png"), side);
        constexpr size_t stride = side * 4;
        // Each wrapped endpoint, including all four corner samples, must match exactly.
        EXPECT_TRUE(std::equal(pixels.begin(), pixels.begin() + stride, pixels.end() - stride));
        for (size_t y = 0; y < side; ++y)
        {
            const auto row = pixels.begin() + y * stride;
            ASSERT_TRUE(std::equal(row, row + 4, row + stride - 4));
        }
        std::array<int, 3> lo{255, 255, 255}, hi{};
        double maxLengthError = 0;
        bool opaque = true;
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            double lengthSquared = 0;
            for (size_t c = 0; c < 3; ++c)
            {
                const int sample = pixels[i + c];
                lo[c] = std::min(lo[c], sample);
                hi[c] = std::max(hi[c], sample);
                const double axis = sample / 127.5 - 1.0;
                lengthSquared += axis * axis;
            }
            maxLengthError = std::max(maxLengthError, std::abs(std::sqrt(lengthSquared) - 1.0));
            opaque &= pixels[i + 3] == 255;
        }
        EXPECT_TRUE(opaque);
        EXPECT_TRUE(hi[0] - lo[0] > 12 && hi[1] - lo[1] > 12);
        if (kind == "normal")
        {
            EXPECT_TRUE(lo[2] > 127);
            EXPECT_TRUE(maxLengthError <= std::sqrt(3.0) / 255.0);
        }
        if (kind == "orm")
        {
            EXPECT_TRUE(lo[0] > 0 && hi[0] == 255);
            const bool metal = family == "forged_trim_bronze" || family == "frontier_timber_plank" ||
                               family == "tactical_carbon_plate";
            EXPECT_EQ(hi[2] > 160, metal);
        }
        if (kind == "emissive")
        {
            EXPECT_TRUE(lo[1] == 0 && hi[1] >= 240);
        }
    }

    void CheckMaterial(const std::string& family)
    {
        Spark::Json::Value material;
        Spark::Json::JsonLimits limits;
        limits.rejectDuplicateKeys = true;
        ASSERT_TRUE(Spark::Json::ParseBounded(Read(assets / "Materials" / (family + ".json")), limits, &material));
        EXPECT_EQ(material["name"].AsString(), family);
        EXPECT_EQ(material["shader"].AsString(), std::string("PBR"));
        for (auto key : {"albedoColor", "emissiveColor"})
        {
            const auto& hex = material[key].AsString();
            EXPECT_TRUE(hex.size() == 7 && hex.front() == '#' &&
                        hex.find_first_not_of("0123456789ABCDEFabcdef", 1) == hex.npos);
        }
        for (auto key : {"roughness", "metallic", "ao"})
        {
            const double scalar = material[key].AsNumber(-1);
            EXPECT_TRUE(std::isfinite(scalar) && scalar >= 0 && scalar <= 1);
        }
        EXPECT_EQ(material.HasKey("emissive"), family == "arcane_runed_basalt");
        for (auto key : {"albedo", "normal", "orm", "emissive"})
        {
            if (std::string_view(key) == "emissive" && !material.HasKey(key))
            {
                continue;
            }
            const auto& texture = material[key].AsString();
            ASSERT_EQ(texture, "Textures/PBR/" + family + "_" + key + ".png");
            CheckAsset(root, "Assets/" + texture);
        }
    }

    void CheckBadge(const std::string& slug)
    {
        const auto pixels = Pixels(assets / "Textures/Badges" / (slug + "_badge.png"), 128);
        size_t opaque = 0, edge = 0, clear = 0;
        std::set<std::array<uint8_t, 3>> colors;
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            const auto alpha = pixels[i + 3];
            if (alpha == 255)
            {
                ++opaque;
                colors.insert({pixels[i], pixels[i + 1], pixels[i + 2]});
            }
            else if (alpha == 0)
            {
                ++clear;
            }
            else
            {
                ++edge;
            }
        }
        EXPECT_TRUE(opaque > 6000 && clear > 3500 && edge > 100);
        EXPECT_TRUE(colors.size() > 32);
    }

    void CheckCue(const std::string& slug, size_t frames)
    {
        const auto wav = Read(assets / "Audio/Showcase" / (slug + ".wav"));
        ASSERT_EQ(wav.size(), 44 + 2 * frames);
        EXPECT_EQ(wav.substr(0, 4), std::string("RIFF"));
        EXPECT_EQ(LittleEndian(wav, 4), wav.size() - 8);
        EXPECT_EQ(wav.substr(8, 8), std::string("WAVEfmt "));
        EXPECT_EQ(LittleEndian(wav, 16), 16u);
        EXPECT_EQ(LittleEndian(wav, 20, 2), 1u);
        EXPECT_EQ(LittleEndian(wav, 22, 2), 1u);
        EXPECT_EQ(LittleEndian(wav, 24), 22050u);
        EXPECT_EQ(LittleEndian(wav, 28), 44100u);
        EXPECT_EQ(LittleEndian(wav, 32, 2), 2u);
        EXPECT_EQ(LittleEndian(wav, 34, 2), 16u);
        EXPECT_EQ(wav.substr(36, 4), std::string("data"));
        EXPECT_EQ(LittleEndian(wav, 40), wav.size() - 44);
        EXPECT_EQ(LittleEndian(wav, 44, 2), 0u);
        EXPECT_EQ(LittleEndian(wav, wav.size() - 2, 2), 0u);
        double energy = 0, peak = 0;
        for (size_t offset = 44; offset < wav.size(); offset += 2)
        {
            const double sample = static_cast<int16_t>(LittleEndian(wav, offset, 2)) / 32768.0;
            peak = std::max(peak, std::abs(sample));
            energy += sample * sample;
        }
        const double rms = std::sqrt(energy / static_cast<double>(frames));
        EXPECT_TRUE(std::isfinite(rms) && rms > 0.04 && rms < 0.5);
        EXPECT_TRUE(peak > 0.5 && peak < 0.95);
        EXPECT_TRUE(rms < peak * 0.65);
    }

    void CheckPose(const Spark::TemplateTransform& pose)
    {
        for (const auto value :
             {pose.posX, pose.posY, pose.posZ, pose.rotX, pose.rotY, pose.rotZ, pose.scaleX, pose.scaleY, pose.scaleZ})
        {
            EXPECT_TRUE(std::isfinite(value));
        }
        EXPECT_TRUE(pose.scaleX > 0 && pose.scaleY > 0 && pose.scaleZ > 0);
    }

    template <class Module>
    void CheckStage(const std::string& name, const std::string& slug, const std::string& material)
    {
        Module module;
        EXPECT_EQ(module.GetModuleInfo().sdkVersion, 17u);
        EXPECT_EQ(std::string(module.GetModuleInfo().name), name);
        const auto& stage = Module::GetShowcase();
        EXPECT_TRUE(stage.material == "Assets/Materials/" + material + ".json");
        EXPECT_TRUE(stage.badge == "Assets/Textures/Badges/" + slug + "_badge.png");
        EXPECT_TRUE(stage.cue == "Assets/Audio/Showcase/" + slug + ".wav");
        for (auto path : {stage.material, stage.badge, stage.cue})
        {
            CheckAsset(root, path);
        }
        EXPECT_TRUE(!stage.sky.empty() && stage.hour >= 0 && stage.hour < 24);
        EXPECT_TRUE(stage.weather <= Spark::WeatherPreset::Cloudy);
        EXPECT_TRUE(stage.keyIntensity > 0 && std::isfinite(stage.keyIntensity));
        for (float channel : {stage.keyColor.x, stage.keyColor.y, stage.keyColor.z})
        {
            EXPECT_TRUE(channel >= 0 && channel <= 1);
        }
        std::set<std::string_view> zones, props;
        for (const auto& zone : stage.zones)
        {
            ASSERT_TRUE(!zone.name.empty() && zones.insert(zone.name).second);
            CheckPose(zone.camera);
            for (const auto& prop : zone.props)
            {
                EXPECT_TRUE(!prop.name.empty() && props.insert(prop.name).second);
                if (prop.mesh.starts_with("Assets/"))
                {
                    CheckAsset(root / "Templates" / name, prop.mesh);
                }
                else
                {
                    EXPECT_TRUE(prop.mesh == "__spark_primitive_Sphere.obj" ||
                                prop.mesh == "__spark_primitive_Cylinder.obj");
                }
                CheckPose(prop.pose);
                for (float channel : {prop.tint.r, prop.tint.g, prop.tint.b, prop.tint.a})
                {
                    EXPECT_TRUE(channel >= 0 && channel <= 1);
                }
                // Reject a camera looking away from either member of the pair.
                const double yaw = zone.camera.rotY * std::numbers::pi / 180;
                const double pitch = zone.camera.rotX * std::numbers::pi / 180;
                const double forward = (prop.pose.posX - zone.camera.posX) * std::sin(yaw) +
                                       (prop.pose.posZ - zone.camera.posZ) * std::cos(yaw);
                EXPECT_TRUE(forward * std::cos(pitch) - (prop.pose.posY - zone.camera.posY) * std::sin(pitch) > 0);
            }
        }
        EXPECT_EQ(zones.size(), 3u);
        EXPECT_EQ(props.size(), 6u);
    }

    template <class Module> void CheckLifecycle()
    {
        Module module;
        ASSERT_TRUE(module.OnLoad(nullptr));
        const auto initial = module.FormatHudSummary();
        ASSERT_TRUE(!initial.empty());
        module.OnResize(0, 0);
        module.OnResize(-1, 480);
        module.OnResize(1920, 1080);
        EXPECT_EQ(module.FormatHudSummary(), initial);
        using Limits = std::numeric_limits<float>;
        for (const auto& zone : Module::GetShowcase().zones)
        {
            module.CycleShowcaseView();
            ASSERT_TRUE(module.GetShowcaseView() == &zone);
            const auto hud = module.FormatHudSummary();
            EXPECT_TRUE(hud.find(zone.name) != hud.npos);
            for (float dt : {Limits::quiet_NaN(), Limits::infinity(), -Limits::infinity(), -1.0f, 0.0f})
            {
                module.OnUpdate(dt);
                EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
                EXPECT_EQ(module.FormatHudSummary(), hud);
            }
            module.OnUpdate(Limits::max());
            EXPECT_EQ(module.GetShowcaseSeconds(), 0.25f);
            module.OnResize(0, 0);
            module.OnRender();
            EXPECT_EQ(module.FormatHudSummary(), hud);
        }
        module.CycleShowcaseView();
        EXPECT_TRUE(module.GetShowcaseView() == nullptr);
        EXPECT_EQ(module.FormatHudSummary(), initial);
        module.OnUpdate(Limits::max());
        module.ToggleControlsLegend();
        module.CycleShowcaseView();
        module.OnUnload();
        module.OnUnload();
        ASSERT_TRUE(module.OnLoad(nullptr));
        EXPECT_TRUE(module.GetShowcaseView() == nullptr && module.IsControlsLegendVisible());
        EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
        EXPECT_EQ(module.FormatHudSummary(), initial);
        module.OnUnload();
    }
} // namespace

TEST(Wave11PbrAudioTemplates_WeatheredAshlarStoneMaterial)
{
    CheckMaterial("weathered_ashlar_stone");
}

TEST(Wave11PbrAudioTemplates_WeatheredAshlarStoneAlbedo)
{
    CheckMap("weathered_ashlar_stone", "albedo");
}

TEST(Wave11PbrAudioTemplates_WeatheredAshlarStoneNormal)
{
    CheckMap("weathered_ashlar_stone", "normal");
}

TEST(Wave11PbrAudioTemplates_WeatheredAshlarStoneOrm)
{
    CheckMap("weathered_ashlar_stone", "orm");
}

TEST(Wave11PbrAudioTemplates_ForgedTrimBronzeMaterial)
{
    CheckMaterial("forged_trim_bronze");
}

TEST(Wave11PbrAudioTemplates_ForgedTrimBronzeAlbedo)
{
    CheckMap("forged_trim_bronze", "albedo");
}

TEST(Wave11PbrAudioTemplates_ForgedTrimBronzeNormal)
{
    CheckMap("forged_trim_bronze", "normal");
}

TEST(Wave11PbrAudioTemplates_ForgedTrimBronzeOrm)
{
    CheckMap("forged_trim_bronze", "orm");
}

TEST(Wave11PbrAudioTemplates_TacticalCarbonPlateMaterial)
{
    CheckMaterial("tactical_carbon_plate");
}

TEST(Wave11PbrAudioTemplates_TacticalCarbonPlateAlbedo)
{
    CheckMap("tactical_carbon_plate", "albedo");
}

TEST(Wave11PbrAudioTemplates_TacticalCarbonPlateNormal)
{
    CheckMap("tactical_carbon_plate", "normal");
}

TEST(Wave11PbrAudioTemplates_TacticalCarbonPlateOrm)
{
    CheckMap("tactical_carbon_plate", "orm");
}

TEST(Wave11PbrAudioTemplates_ArcaneRunedBasaltMaterial)
{
    CheckMaterial("arcane_runed_basalt");
}

TEST(Wave11PbrAudioTemplates_ArcaneRunedBasaltAlbedo)
{
    CheckMap("arcane_runed_basalt", "albedo");
}

TEST(Wave11PbrAudioTemplates_ArcaneRunedBasaltNormal)
{
    CheckMap("arcane_runed_basalt", "normal");
}

TEST(Wave11PbrAudioTemplates_ArcaneRunedBasaltOrm)
{
    CheckMap("arcane_runed_basalt", "orm");
}

TEST(Wave11PbrAudioTemplates_ArcaneRunedBasaltEmissive)
{
    CheckMap("arcane_runed_basalt", "emissive");
}

TEST(Wave11PbrAudioTemplates_RacingAsphaltCurbMaterial)
{
    CheckMaterial("racing_asphalt_curb");
}

TEST(Wave11PbrAudioTemplates_RacingAsphaltCurbAlbedo)
{
    CheckMap("racing_asphalt_curb", "albedo");
}

TEST(Wave11PbrAudioTemplates_RacingAsphaltCurbNormal)
{
    CheckMap("racing_asphalt_curb", "normal");
}

TEST(Wave11PbrAudioTemplates_RacingAsphaltCurbOrm)
{
    CheckMap("racing_asphalt_curb", "orm");
}

TEST(Wave11PbrAudioTemplates_FrontierTimberPlankMaterial)
{
    CheckMaterial("frontier_timber_plank");
}

TEST(Wave11PbrAudioTemplates_FrontierTimberPlankAlbedo)
{
    CheckMap("frontier_timber_plank", "albedo");
}

TEST(Wave11PbrAudioTemplates_FrontierTimberPlankNormal)
{
    CheckMap("frontier_timber_plank", "normal");
}

TEST(Wave11PbrAudioTemplates_FrontierTimberPlankOrm)
{
    CheckMap("frontier_timber_plank", "orm");
}

TEST(Wave11PbrAudioTemplates_Blank3DBadge)
{
    CheckBadge("blank_3d");
}

TEST(Wave11PbrAudioTemplates_Blank3DCue)
{
    CheckCue("blank_3d", 176400u);
}

TEST(Wave11PbrAudioTemplates_Blank3DStage)
{
    CheckStage<Blank3DModule>("Blank3D", "blank_3d", "weathered_ashlar_stone");
}

TEST(Wave11PbrAudioTemplates_Blank3DLifecycle)
{
    CheckLifecycle<Blank3DModule>();
}

TEST(Wave11PbrAudioTemplates_EmptyProjectBadge)
{
    CheckBadge("empty_project");
}

TEST(Wave11PbrAudioTemplates_EmptyProjectCue)
{
    CheckCue("empty_project", 176400u);
}

TEST(Wave11PbrAudioTemplates_EmptyProjectStage)
{
    CheckStage<EmptyProjectModule>("EmptyProject", "empty_project", "forged_trim_bronze");
}

TEST(Wave11PbrAudioTemplates_EmptyProjectLifecycle)
{
    CheckLifecycle<EmptyProjectModule>();
}

TEST(Wave11PbrAudioTemplates_FPSStarterBadge)
{
    CheckBadge("fps_starter");
}

TEST(Wave11PbrAudioTemplates_FPSStarterCue)
{
    CheckCue("fps_starter", 176400u);
}

TEST(Wave11PbrAudioTemplates_FPSStarterStage)
{
    CheckStage<FPSStarterModule>("FPSStarter", "fps_starter", "tactical_carbon_plate");
}

TEST(Wave11PbrAudioTemplates_FPSStarterLifecycle)
{
    CheckLifecycle<FPSStarterModule>();
}

TEST(Wave11PbrAudioTemplates_MMOStarterBadge)
{
    CheckBadge("mmo_starter");
}

TEST(Wave11PbrAudioTemplates_MMOStarterCue)
{
    CheckCue("mmo_starter", 220500u);
}

TEST(Wave11PbrAudioTemplates_MMOStarterStage)
{
    CheckStage<MMOStarterModule>("MMOStarter", "mmo_starter", "arcane_runed_basalt");
}

TEST(Wave11PbrAudioTemplates_MMOStarterLifecycle)
{
    CheckLifecycle<MMOStarterModule>();
}

TEST(Wave11PbrAudioTemplates_MultiplayerArenaBadge)
{
    CheckBadge("multiplayer_arena");
}

TEST(Wave11PbrAudioTemplates_MultiplayerArenaCue)
{
    CheckCue("multiplayer_arena", 66150u);
}

TEST(Wave11PbrAudioTemplates_MultiplayerArenaStage)
{
    CheckStage<MultiplayerArenaModule>("MultiplayerArena", "multiplayer_arena", "racing_asphalt_curb");
}

TEST(Wave11PbrAudioTemplates_MultiplayerArenaLifecycle)
{
    CheckLifecycle<MultiplayerArenaModule>();
}

TEST(Wave11PbrAudioTemplates_PlatformerKitBadge)
{
    CheckBadge("platformer_kit");
}

TEST(Wave11PbrAudioTemplates_PlatformerKitCue)
{
    CheckCue("platformer_kit", 52920u);
}

TEST(Wave11PbrAudioTemplates_PlatformerKitStage)
{
    CheckStage<PlatformerKitModule>("PlatformerKit", "platformer_kit", "forged_trim_bronze");
}

TEST(Wave11PbrAudioTemplates_PlatformerKitLifecycle)
{
    CheckLifecycle<PlatformerKitModule>();
}

TEST(Wave11PbrAudioTemplates_RPGStarterBadge)
{
    CheckBadge("rpg_starter");
}

TEST(Wave11PbrAudioTemplates_RPGStarterCue)
{
    CheckCue("rpg_starter", 220500u);
}

TEST(Wave11PbrAudioTemplates_RPGStarterStage)
{
    CheckStage<RPGStarterModule>("RPGStarter", "rpg_starter", "frontier_timber_plank");
}

TEST(Wave11PbrAudioTemplates_RPGStarterLifecycle)
{
    CheckLifecycle<RPGStarterModule>();
}

TEST(Wave11PbrAudioTemplates_ThirdPersonStarterBadge)
{
    CheckBadge("third_person_starter");
}

TEST(Wave11PbrAudioTemplates_ThirdPersonStarterCue)
{
    CheckCue("third_person_starter", 176400u);
}

TEST(Wave11PbrAudioTemplates_ThirdPersonStarterStage)
{
    CheckStage<ThirdPersonStarterModule>("ThirdPersonStarter", "third_person_starter", "weathered_ashlar_stone");
}

TEST(Wave11PbrAudioTemplates_ThirdPersonStarterLifecycle)
{
    CheckLifecycle<ThirdPersonStarterModule>();
}

TEST(Wave11PbrAudioTemplates_TopDownStarterBadge)
{
    CheckBadge("top_down_starter");
}

TEST(Wave11PbrAudioTemplates_TopDownStarterCue)
{
    CheckCue("top_down_starter", 26460u);
}

TEST(Wave11PbrAudioTemplates_TopDownStarterStage)
{
    CheckStage<TopDownStarterModule>("TopDownStarter", "top_down_starter", "tactical_carbon_plate");
}

TEST(Wave11PbrAudioTemplates_TopDownStarterLifecycle)
{
    CheckLifecycle<TopDownStarterModule>();
}
