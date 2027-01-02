/** @file TestWave12BlenderFantasyPolish.cpp
 * Unconditional checks of Wave 12 exports and the runtime's shared vista/camera descriptors.
 * The kit validator verifies the hashes of every exported file.
 */
#include "TestFramework.h"
#include <Spark/JsonUtils.h>
#include "../GameModules/SparkGameRPG/Source/World/RPGLandmarks.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGLandmarks.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWLandmarks.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOLandmarks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    using Json = Spark::Json::Value;
    using Point = std::array<double, 3>;

    fs::path PolishPath(std::string_view relative)
    {
        ASSERT_FALSE(relative.empty());
        const fs::path path{std::string(relative)};
        ASSERT_FALSE(path.is_absolute());
        ASSERT_FALSE(path.has_root_name());
        ASSERT_EQ(relative.find('\\'), std::string_view::npos);
        for (const auto& component : path)
        {
            ASSERT_TRUE(component != "." && component != "..");
        }
        const auto full = fs::path(SPARK_TEST_SOURCE_DIR) / path;
        ASSERT_TRUE(fs::is_regular_file(full));
        ASSERT_FALSE(fs::is_symlink(full));
        ASSERT_TRUE(fs::file_size(full) > std::uintmax_t{0});
        return full;
    }

    std::string PolishRead(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.is_open());
        std::ostringstream output;
        output << input.rdbuf();
        ASSERT_FALSE(input.bad());
        return output.str();
    }

    Json PolishManifest(const char* module)
    {
        Json result;
        ASSERT_TRUE(Spark::Json::ParseStrict(
            PolishRead(PolishPath(std::string("Art/Blender/") + module + "/provenance.json")), &result));
        EXPECT_EQ(result["module"].AsString(), std::string(module));
        EXPECT_EQ(result["schema_version"].AsInt(), 1);
        return result;
    }

    Json PolishAsset(const char* module, const char* name)
    {
        const auto manifest = PolishManifest(module);
        Json result;
        size_t matches = 0;
        for (size_t index = 0; index < manifest["assets"].Size(); ++index)
        {
            if (manifest["assets"][index]["name"].AsString() == name)
            {
                result = manifest["assets"][index];
                ++matches;
            }
        }
        ASSERT_EQ(matches, size_t{1});
        return result;
    }

    struct PolishMesh
    {
        static constexpr double Unbounded = std::numeric_limits<double>::infinity();
        size_t vertices = 0, triangles = 0, uvs = 0, normals = 0;
        Point low{Unbounded, Unbounded, Unbounded};
        Point high{-Unbounded, -Unbounded, -Unbounded};
        std::set<std::string> materials;
    };

    PolishMesh PolishSummary(const Json& record)
    {
        const auto path = PolishPath(record["obj_path"].AsString());
        PolishMesh result;
        std::istringstream input(PolishRead(path));
        std::string line, material;
        size_t libraries = 0;
        while (std::getline(input, line))
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "v")
            {
                Point vertex{};
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> vertex[axis]));
                    ASSERT_TRUE(std::isfinite(vertex[axis]));
                    result.low[axis] = (std::min)(result.low[axis], vertex[axis]);
                    result.high[axis] = (std::max)(result.high[axis], vertex[axis]);
                }
                ++result.vertices;
            }
            else if (kind == "vt")
            {
                double u = 0.0, v = 0.0;
                ASSERT_TRUE(static_cast<bool>(row >> u >> v));
                EXPECT_TRUE(u >= -1.0e-5 && u <= 1.00001);
                EXPECT_TRUE(v >= -1.0e-5 && v <= 1.00001);
                ++result.uvs;
            }
            else if (kind == "vn")
            {
                Point normal{};
                ASSERT_TRUE(static_cast<bool>(row >> normal[0] >> normal[1] >> normal[2]));
                EXPECT_NEAR(std::hypot(normal[0], normal[1], normal[2]), 1.0, 0.001);
                ++result.normals;
            }
            else if (kind == "usemtl")
            {
                ASSERT_TRUE(static_cast<bool>(row >> material));
            }
            else if (kind == "mtllib")
            {
                std::string library;
                ASSERT_TRUE(static_cast<bool>(row >> library));
                EXPECT_EQ(library, path.stem().string() + ".mtl");
                ++libraries;
            }
            else if (kind == "f")
            {
                std::string a, b, c, excess;
                ASSERT_TRUE(static_cast<bool>(row >> a >> b >> c));
                EXPECT_FALSE(static_cast<bool>(row >> excess));
                ASSERT_FALSE(material.empty());
                result.materials.insert(material);
                ++result.triangles;
            }
        }
        EXPECT_EQ(libraries, size_t{1});
        EXPECT_GT(result.vertices, size_t{3});
        EXPECT_GT(result.uvs, size_t{0});
        EXPECT_GT(result.normals, size_t{0});
        EXPECT_GT(result.triangles, size_t{0});
        EXPECT_EQ(result.triangles, static_cast<size_t>(record["triangle_count"].AsInt()));
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_GT(result.high[axis], result.low[axis]);
            EXPECT_NEAR(result.low[axis], record["bounds"]["min"][axis].AsNumber(), 1.0e-5);
            EXPECT_NEAR(result.high[axis], record["bounds"]["max"][axis].AsNumber(), 1.0e-5);
        }
        return result;
    }

    void PolishPaths(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        std::set<fs::path> paths;
        for (const auto& record : {asset, asset["variants"]["lod1"], asset["variants"]["collision"]})
        {
            const auto obj = PolishPath(record["obj_path"].AsString());
            const auto mtl = PolishPath(record["mtl_path"].AsString());
            EXPECT_TRUE(paths.insert(obj).second);
            EXPECT_TRUE(paths.insert(mtl).second);
            EXPECT_EQ(mtl, obj.parent_path() / (obj.stem().string() + ".mtl"));
        }
        EXPECT_EQ(fs::path(asset["obj_path"].AsString()).stem().string(), std::string(name));
        EXPECT_EQ(fs::path(asset["variants"]["lod1"]["obj_path"].AsString()).stem().string(),
                  std::string(name) + "_lod1");
        EXPECT_EQ(fs::path(asset["variants"]["collision"]["obj_path"].AsString()).stem().string(),
                  std::string(name) + "_collision");
    }

    void PolishGeometry(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        const auto mesh = PolishSummary(asset);
        ASSERT_TRUE(asset["triangle_budget"].AsInt() > 0);
        EXPECT_LE(mesh.triangles, static_cast<size_t>(asset["triangle_budget"].AsInt()));
        EXPECT_NEAR(mesh.low[1], 0.0, 1.0e-5);
        EXPECT_GE(mesh.materials.size(), size_t{3});
    }

    void PolishMaterials(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        std::map<std::string, Point> diffuse;
        std::string active, line;
        std::istringstream input(PolishRead(PolishPath(asset["mtl_path"].AsString())));
        while (std::getline(input, line))
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "newmtl")
            {
                ASSERT_TRUE(static_cast<bool>(row >> active));
                EXPECT_FALSE(diffuse.contains(active));
            }
            else if (kind == "Kd")
            {
                ASSERT_FALSE(active.empty());
                Point color{};
                for (double& channel : color)
                {
                    ASSERT_TRUE(static_cast<bool>(row >> channel));
                    EXPECT_TRUE(std::isfinite(channel));
                    EXPECT_GE(channel, 0.0);
                    EXPECT_LE(channel, 1.0);
                }
                EXPECT_TRUE(diffuse.emplace(active, color).second);
            }
        }
        std::set<Point> usedColors;
        const auto mesh = PolishSummary(asset);
        for (const auto& material : mesh.materials)
        {
            ASSERT_TRUE(diffuse.contains(material));
            usedColors.insert(diffuse.at(material));
        }
        EXPECT_GE(usedColors.size(), size_t{3});
    }

    void PolishLod(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        const auto full = PolishSummary(asset);
        const auto reduced = PolishSummary(asset["variants"]["lod1"]);
        EXPECT_LT(reduced.triangles, full.triangles);
        EXPECT_LE(reduced.triangles * 5, full.triangles * 2);
        EXPECT_GE(reduced.materials.size(), size_t{2});
        EXPECT_GT(asset["variants"]["lod1"]["decimate_ratio"].AsNumber(), 0.0);
        EXPECT_LT(asset["variants"]["lod1"]["decimate_ratio"].AsNumber(), 1.0);
    }

    void PolishLodEnvelope(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        const auto full = PolishSummary(asset);
        const auto reduced = PolishSummary(asset["variants"]["lod1"]);
        EXPECT_NEAR(reduced.low[1], 0.0, 0.04);
        for (size_t axis = 0; axis < 3; ++axis)
        {
            // Collapsed vertices remain in the source envelope and retain the silhouette's main span.
            EXPECT_GE(reduced.low[axis], full.low[axis] - 0.04);
            EXPECT_LE(reduced.high[axis], full.high[axis] + 0.04);
            EXPECT_GE(reduced.high[axis] - reduced.low[axis], (full.high[axis] - full.low[axis]) * 0.8);
        }
    }

    // Edge collapse can extrapolate UVs outside the tile even if the full mesh is valid.
    // The small coin rims in loot_pile_lod1 exposed this on Blender 5.2.
    void PolishKitLods(const char* module)
    {
        const auto manifest = PolishManifest(module);
        const auto& assets = manifest["assets"];
        ASSERT_TRUE(assets.Size() > 0);
        for (size_t i = 0; i < assets.Size(); ++i)
        {
            const auto& asset = assets[i];
            const auto mesh = PolishSummary(asset["variants"]["lod1"]);
            EXPECT_LT(mesh.triangles, static_cast<size_t>(asset["triangle_count"].AsInt()));
        }
    }

    void PolishCollision(const char* module, const char* name)
    {
        const auto asset = PolishAsset(module, name);
        const auto& record = asset["variants"]["collision"];
        const auto mesh = PolishSummary(record);
        EXPECT_TRUE(record["kind"].AsString() == "hull" || record["kind"].AsString() == "box");
        EXPECT_LE(mesh.triangles, static_cast<size_t>(record["triangle_cap"].AsInt()));
        EXPECT_LE(mesh.triangles, size_t{200});
        EXPECT_LT(mesh.triangles, static_cast<size_t>(asset["triangle_count"].AsInt()));
        EXPECT_NEAR(mesh.low[1], 0.0, 1.0e-5);
    }

    void PolishDigest(const Json& value)
    {
        ASSERT_TRUE(value.IsString());
        const auto digest = value.AsString();
        ASSERT_EQ(digest.size(), size_t{64});
        EXPECT_TRUE(
            std::all_of(digest.begin(), digest.end(), [](char character)
                        { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }));
    }

    void PolishProvenance(const char* module, const char* name)
    {
        const auto manifest = PolishManifest(module);
        EXPECT_EQ(manifest["blender_version"].AsString(), std::string("5.2.1 LTS"));
        for (const char* key : {"blend", "author_script", "library", "license"})
        {
            PolishPath(manifest[key]["path"].AsString());
            PolishDigest(manifest[key]["sha256"]);
        }
        EXPECT_EQ(manifest["library"]["path"].AsString(), std::string("tools/blender/spark_kit.py"));
        EXPECT_EQ(manifest["license"]["name"].AsString(), std::string("Spark Open License 1.0"));
        EXPECT_STR_CONTAINS(manifest["export_convention"].AsString(), "Y-up");
        PolishDigest(manifest["blend"]["scene_sha256"]);
        // Blender 5.2 saves these sources with Zstandard compression.
        std::ifstream blend(PolishPath(manifest["blend"]["path"].AsString()), std::ios::binary);
        std::array<char, 4> magic{};
        ASSERT_TRUE(static_cast<bool>(blend.read(magic.data(), static_cast<std::streamsize>(magic.size()))));
        EXPECT_EQ(std::string(magic.data(), magic.size()), std::string("\x28\xb5\x2f\xfd", 4));
        const auto asset = PolishAsset(module, name);
        Json references;
        ASSERT_TRUE(Spark::Json::ParseStrict(
            PolishRead(PolishPath(std::string("GameModules/") + module + "/asset-references.json")), &references));
        const auto& records = references["references"];
        size_t matches = 0;
        for (size_t i = 0; i < records.Size(); ++i)
        {
            if (records[i]["path"].AsString() == asset["obj_path"].AsString())
            {
                EXPECT_EQ(records[i]["sha256"].AsString(), asset["obj_sha256"].AsString());
                ++matches;
            }
        }
        EXPECT_EQ(matches, size_t{1});
        for (const auto& record : {asset, asset["variants"]["lod1"], asset["variants"]["collision"]})
        {
            PolishDigest(record["obj_sha256"]);
            PolishDigest(record["mtl_sha256"]);
        }
    }

    template <typename Landmark> void PolishDescriptor(const Landmark& vista, const char* module, const char* name)
    {
        ASSERT_TRUE(IsValid(vista));
        EXPECT_EQ(std::string(vista.path), PolishAsset(module, name)["obj_path"].AsString());
        EXPECT_NEAR(vista.y, 0.0f, 1.0e-5f);
        auto invalid = vista;
        invalid.path = nullptr;
        EXPECT_FALSE(IsValid(invalid));
        invalid = vista;
        invalid.name = nullptr;
        EXPECT_FALSE(IsValid(invalid));
        invalid = vista;
        invalid.scale = 0;
        EXPECT_FALSE(IsValid(invalid));
        invalid.scale = -1;
        EXPECT_FALSE(IsValid(invalid));
        invalid = vista;
        invalid.x = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(IsValid(invalid));
        invalid = vista;
        invalid.yaw = std::numeric_limits<float>::infinity();
        EXPECT_FALSE(IsValid(invalid));
        invalid = vista;
        invalid.path = "Assets/Models/../foreign.obj";
        EXPECT_FALSE(IsValid(invalid));
        invalid.path = "";
        EXPECT_FALSE(IsValid(invalid));
        invalid.path = "Assets/Models/unregistered.obj";
        EXPECT_FALSE(IsValid(invalid));
    }

    template <typename Landmark> void PolishPlacedEnvelope(const Landmark& vista, const char* module, const char* name)
    {
        const auto mesh = PolishSummary(PolishAsset(module, name));
        const auto box = BoundsFor(vista);
        const double radians = vista.yaw * 0.017453292519943295;
        for (int corner = 0; corner < 8; ++corner)
        {
            const double x = ((corner & 1) ? mesh.high[0] : mesh.low[0]) * vista.scale;
            const double y = ((corner & 2) ? mesh.high[1] : mesh.low[1]) * vista.scale;
            const double z = ((corner & 4) ? mesh.high[2] : mesh.low[2]) * vista.scale;
            const double worldX = vista.x + x * std::cos(radians) + z * std::sin(radians);
            const double worldZ = vista.z - x * std::sin(radians) + z * std::cos(radians);
            EXPECT_GE(worldX, box.minX - 1.0e-4);
            EXPECT_LE(worldX, box.maxX + 1.0e-4);
            EXPECT_GE(vista.y + y, box.minY - 1.0e-4);
            EXPECT_LE(vista.y + y, box.maxY + 1.0e-4);
            EXPECT_GE(worldZ, box.minZ - 1.0e-4);
            EXPECT_LE(worldZ, box.maxZ + 1.0e-4);
        }
        EXPECT_NEAR(box.minY, vista.y, 1.0e-5f);
    }

    template <typename Landmark, typename Layout> void PolishSpacing(const Landmark& vista, const Layout& layout)
    {
        ASSERT_TRUE(IsValid(vista));
        ASSERT_EQ(layout.size(), size_t{3});
        const auto a = BoundsFor(vista);
        for (const auto& old : layout)
        {
            ASSERT_TRUE(IsValid(old));
            EXPECT_NE(std::string(vista.name), std::string(old.name));
            EXPECT_NE(std::string(vista.path), std::string(old.path));
            const auto b = BoundsFor(old);
            EXPECT_TRUE(a.maxX < b.minX || b.maxX < a.minX || a.maxZ < b.minZ || b.maxZ < a.minZ);
        }
    }

    template <typename Staging>
    void PolishFraming(const Staging& showcase, const std::array<float, 3>& position,
                       const std::array<float, 3>& target, const std::array<float, 3>& rotation, float fov,
                       float nearPlane, float farPlane)
    {
        EXPECT_GT(fov, 0.0f);
        EXPECT_LT(fov, 180.0f);
        EXPECT_GT(nearPlane, 0.0f);
        EXPECT_GT(farPlane, nearPlane);
        constexpr double radians = 0.017453292519943295;
        const double pitch = rotation[0] * radians, yaw = rotation[1] * radians;
        const Point forward{std::cos(pitch) * std::sin(yaw), -std::sin(pitch), std::cos(pitch) * std::cos(yaw)};
        const Point right{std::cos(yaw), 0.0, -std::sin(yaw)};
        const Point up{std::sin(pitch) * std::sin(yaw), std::cos(pitch), std::sin(pitch) * std::cos(yaw)};
        double targetDistanceSquared = 0, targetAlongForward = 0;
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_TRUE(std::isfinite(position[axis]) && std::isfinite(target[axis]) && std::isfinite(rotation[axis]));
            const double delta = target[axis] - position[axis];
            targetDistanceSquared += delta * delta;
            targetAlongForward += delta * forward[axis];
        }
        ASSERT_TRUE(targetDistanceSquared > 0.0);
        EXPECT_NEAR(targetAlongForward / std::sqrt(targetDistanceSquared), 1.0, 1.0e-4);
        const double slope = std::tan(fov * radians * 0.5);
        ASSERT_EQ(showcase.size(), size_t{4});
        std::set<std::string_view> staged;
        for (const auto& entry : showcase)
        {
            ASSERT_TRUE(IsValid(entry));
            EXPECT_TRUE(staged.insert(entry.path).second);
            const auto box = BoundsFor(entry);
            for (int corner = 0; corner < 8; ++corner)
            {
                const Point delta{((corner & 1) ? box.maxX : box.minX) - position[0],
                                  ((corner & 2) ? box.maxY : box.minY) - position[1],
                                  ((corner & 4) ? box.maxZ : box.minZ) - position[2]};
                double depth = 0, horizontal = 0, vertical = 0;
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    depth += delta[axis] * forward[axis];
                    horizontal += delta[axis] * right[axis];
                    vertical += delta[axis] * up[axis];
                }
                EXPECT_GT(depth, nearPlane);
                EXPECT_LT(depth, farPlane);
                EXPECT_LT(std::abs(vertical), depth * slope);
                EXPECT_LT(std::abs(horizontal), depth * slope * (16.0 / 9.0));
            }
        }
    }
} // namespace

TEST(Wave12BlenderFantasy_RpgHarvestWindmillExportPathsAndUniqueVariants)
{
    PolishPaths("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgReducedKitUvsAndNormals)
{
    PolishKitLods("SparkGameRPG");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillGeometryBoundsAndGroundPivot)
{
    PolishGeometry("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillAssignedMaterialPalette)
{
    PolishMaterials("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillLodTriangleReduction)
{
    PolishLod("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillLodSilhouetteEnvelope)
{
    PolishLodEnvelope("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillCollisionProxyBudgetAndGrounding)
{
    PolishCollision("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillSourceAndExportProvenance)
{
    PolishProvenance("SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillVistaDescriptorAndInvalidInputs)
{
    PolishDescriptor(RPGLandmarks::Vista, "SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillVistaContainsExportedBounds)
{
    PolishPlacedEnvelope(RPGLandmarks::Vista, "SparkGameRPG", "rpg_harvest_windmill");
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillVistaClearsPreviousLandmarks)
{
    PolishSpacing(RPGLandmarks::Vista, RPGLandmarks::Layout);
}

TEST(Wave12BlenderFantasy_RpgHarvestWindmillVistaCameraFrustum)
{
    PolishFraming(RPGLandmarks::Showcase, RPGLandmarks::CameraPosition, RPGLandmarks::CameraTarget,
                  RPGLandmarks::CameraRotation, RPGLandmarks::CameraFov, RPGLandmarks::CameraNear,
                  RPGLandmarks::CameraFar);
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryExportPathsAndUniqueVariants)
{
    PolishPaths("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgReducedKitUvsAndNormals)
{
    PolishKitLods("SparkGameARPG");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryGeometryBoundsAndGroundPivot)
{
    PolishGeometry("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryAssignedMaterialPalette)
{
    PolishMaterials("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryLodTriangleReduction)
{
    PolishLod("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryLodSilhouetteEnvelope)
{
    PolishLodEnvelope("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryCollisionProxyBudgetAndGrounding)
{
    PolishCollision("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfrySourceAndExportProvenance)
{
    PolishProvenance("SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryVistaDescriptorAndInvalidInputs)
{
    PolishDescriptor(ARPGLandmarks::Vista, "SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryVistaContainsExportedBounds)
{
    PolishPlacedEnvelope(ARPGLandmarks::Vista, "SparkGameARPG", "arpg_eclipse_belfry");
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryVistaClearsPreviousLandmarks)
{
    PolishSpacing(ARPGLandmarks::Vista, ARPGLandmarks::Layout);
}

TEST(Wave12BlenderFantasy_ArpgEclipseBelfryVistaCameraFrustum)
{
    PolishFraming(ARPGLandmarks::Showcase, ARPGLandmarks::CameraPosition, ARPGLandmarks::CameraTarget,
                  ARPGLandmarks::CameraRotation, ARPGLandmarks::CameraFov, ARPGLandmarks::CameraNear,
                  ARPGLandmarks::CameraFar);
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportExportPathsAndUniqueVariants)
{
    PolishPaths("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldReducedKitUvsAndNormals)
{
    PolishKitLods("SparkGameOpenWorld");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportGeometryBoundsAndGroundPivot)
{
    PolishGeometry("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportAssignedMaterialPalette)
{
    PolishMaterials("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportLodTriangleReduction)
{
    PolishLod("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportLodSilhouetteEnvelope)
{
    PolishLodEnvelope("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportCollisionProxyBudgetAndGrounding)
{
    PolishCollision("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportSourceAndExportProvenance)
{
    PolishProvenance("SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportVistaDescriptorAndInvalidInputs)
{
    PolishDescriptor(OWLandmarks::Vista, "SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportVistaContainsExportedBounds)
{
    PolishPlacedEnvelope(OWLandmarks::Vista, "SparkGameOpenWorld", "ow_skytrail_kiteport");
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportVistaClearsPreviousLandmarks)
{
    PolishSpacing(OWLandmarks::Vista, OWLandmarks::Layout);
}

TEST(Wave12BlenderFantasy_OpenWorldSkytrailKiteportVistaCameraFrustum)
{
    PolishFraming(OWLandmarks::Showcase, OWLandmarks::CameraPosition, OWLandmarks::CameraTarget,
                  OWLandmarks::CameraRotation, OWLandmarks::CameraFov, OWLandmarks::CameraNear, OWLandmarks::CameraFar);
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseExportPathsAndUniqueVariants)
{
    PolishPaths("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoReducedKitUvsAndNormals)
{
    PolishKitLods("SparkGameMMO");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseGeometryBoundsAndGroundPivot)
{
    PolishGeometry("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseAssignedMaterialPalette)
{
    PolishMaterials("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseLodTriangleReduction)
{
    PolishLod("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseLodSilhouetteEnvelope)
{
    PolishLodEnvelope("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseCollisionProxyBudgetAndGrounding)
{
    PolishCollision("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseSourceAndExportProvenance)
{
    PolishProvenance("SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseVistaDescriptorAndInvalidInputs)
{
    PolishDescriptor(MMOLandmarks::Vista, "SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseVistaContainsExportedBounds)
{
    PolishPlacedEnvelope(MMOLandmarks::Vista, "SparkGameMMO", "mmo_tidewatch_lighthouse");
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseVistaClearsPreviousLandmarks)
{
    PolishSpacing(MMOLandmarks::Vista, MMOLandmarks::Layout);
}

TEST(Wave12BlenderFantasy_MmoTidewatchLighthouseVistaCameraFrustum)
{
    PolishFraming(MMOLandmarks::Showcase, MMOLandmarks::CameraPosition, MMOLandmarks::CameraTarget,
                  MMOLandmarks::CameraRotation, MMOLandmarks::CameraFov, MMOLandmarks::CameraNear,
                  MMOLandmarks::CameraFar);
}
