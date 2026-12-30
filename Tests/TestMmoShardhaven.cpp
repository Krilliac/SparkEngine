/** Shardhaven. CPU imports, ECS hub ownership, spawn clearance and both camera modes. */
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameMMO/Source/World/Shardhaven.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <sstream>
#include <string>
#include <string_view>

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

namespace
{
    using HarbourMesh = Spark::Graphics::Detail::OBJStaticMeshData;
    const std::filesystem::path harbourRoot(SPARK_TEST_SOURCE_DIR);

    HarbourMesh ImportHarbour(const std::string& mesh)
    {
        HarbourMesh data;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(harbourRoot / mesh, data, error));
        ASSERT_FALSE(data.vertices.empty());
        ASSERT_FALSE(data.indices.empty());
        return data;
    }

    Spark::Json::Value ReadHarbour(const std::string& path)
    {
        std::ifstream file(harbourRoot / path, std::ios::binary);
        ASSERT_TRUE(file.good());
        std::ostringstream text;
        text << file.rdbuf();
        Spark::Json::Value document;
        ASSERT_TRUE(Spark::Json::ParseStrict(text.str(), &document));
        return document;
    }

    std::set<std::string> HarbourModels()
    {
        const auto provenance = ReadHarbour("Art/Blender/SparkGameMMO/Shardhaven/provenance.json");
        std::set<std::string> models;
        const auto& assets = provenance["assets"];
        for (size_t i = 0; i < assets.Size(); ++i)
        {
            const auto path = assets[i]["obj_path"].AsString();
            ASSERT_TRUE(path.starts_with("Assets/Models/MMO/Shardhaven/"));
            ASSERT_TRUE(models.insert(path).second);
        }
        return models;
    }
} // namespace

TEST(MmoShardhaven_AllExportsLoadWithAssignedMaterialRanges)
{
    const auto models = HarbourModels();
    ASSERT_EQ(models.size(), size_t{13});
    for (const auto& file : models)
    {
        const auto data = ImportHarbour(file);
        std::set<int> used;
        size_t cursor = 0;
        for (const auto& range : data.submeshes)
        {
            EXPECT_TRUE(range.materialId >= 0);
            EXPECT_TRUE(used.insert(range.materialId).second);
            EXPECT_EQ(cursor, static_cast<size_t>(range.indexStart));
            EXPECT_GT(range.indexCount, 0u);
            EXPECT_EQ(range.indexCount % 3, 0u);
            cursor += range.indexCount;
        }
        EXPECT_EQ(cursor, data.indices.size());
        EXPECT_TRUE(std::ranges::all_of(data.vertices,
                                        [](const auto& v)
                                        {
                                            return std::isfinite(v.texCoord[0]) && std::isfinite(v.texCoord[1]) &&
                                                   std::abs(std::hypot(v.normal[0], v.normal[1], v.normal[2]) - 1.0f) <
                                                       .001f;
                                        }));
    }
}

TEST(MmoShardhaven_FollowArmStaysFiniteAndContinuousAtDistrictBoundaries)
{
    using MMO::Shardhaven::Follow;
    for (int ix = -40; ix <= 40; ix++)
    {
        for (int iz = -30; iz <= 35; iz++)
        {
            const float x = static_cast<float>(ix), z = static_cast<float>(iz);
            const auto pose = Follow(x, z);
            EXPECT_TRUE(pose.height >= 5 && pose.height < 16 && pose.distance > 0 && pose.distance < 16);
            // A short stride cannot snap the rig across a district seam.
            const auto adjacent = Follow(x + .05f, z + .05f);
            EXPECT_LT(std::abs(adjacent.height - pose.height), .18f);
            EXPECT_LT(std::abs(adjacent.distance - pose.distance), .3f);
        }
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    class HarbourContext final : public EngineContext
    {
      public:
        bool IsHeadless() const override { return false; }
    };

    struct Harbour
    {
        World world;
        HarbourContext context;
        MMO::MMOWorldSetup setup;
        Harbour()
        {
            context.SetWorld(&world);
            ASSERT_TRUE(setup.Initialize(&context));
            setup.SyncShowcaseHub(1, false, 0, 1, 0, true);
        }
        ~Harbour() { setup.Shutdown(); }
        Harbour(const Harbour&) = delete;
        Harbour& operator=(const Harbour&) = delete;

        template <class T> T* Component(std::string_view name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    T* component = world.GetComponent<T>(id);
                    ASSERT_TRUE(component != nullptr);
                    return component;
                }
            }
            throw std::runtime_error("Missing harbour entity " + std::string(name));
        }
    };
} // namespace

TEST(MmoShardhaven_RealHubConsumesEveryMeshAndPaintedSurface)
{
    Harbour hub;
    std::set<std::string> actual;
    for (const auto id : hub.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& mesh = *hub.world.GetComponent<MeshRenderer>(id);
        if (mesh.meshPath.starts_with("Assets/Models/MMO/Shardhaven/"))
        {
            EXPECT_TRUE(mesh.visible);
            actual.insert(mesh.meshPath);
        }
    }
    EXPECT_TRUE(actual == HarbourModels());
    for (auto name : {"MMO_CourtyardMeadow", "MMO_TownSquarePlaza", "MMO_HarbourDawn"})
    {
        const auto* mesh = hub.Component<MeshRenderer>(name);
        const auto paint = ReadHarbour(mesh->materialPath);
        const auto albedo = paint["albedo"].AsString();
        EXPECT_TRUE(std::filesystem::is_regular_file(harbourRoot / albedo));
        EXPECT_TRUE(std::filesystem::path(albedo).stem() == std::filesystem::path(mesh->meshPath).stem());
    }
    const auto* plaza = hub.Component<MeshRenderer>("MMO_TownSquarePlaza");
    const auto surface = ReadHarbour(plaza->materialPath);
    EXPECT_TRUE(std::filesystem::is_regular_file(harbourRoot / surface["normal"].AsString()));
    const auto oldCount = hub.world.GetEntityCount();
    hub.setup.SyncShowcaseHub(3, true, 12, 1, -6, true);
    EXPECT_NEAR(plaza->baseColorTint.z, .35f, .0001f);
    EXPECT_EQ(hub.world.GetEntityCount(), oldCount);
    hub.setup.ClearShowcaseHub();
    EXPECT_EQ(hub.world.GetEntityCount(), size_t{0});
}

TEST(MmoShardhaven_StockSpawnIsOnThePaversClearOfTheFountainRim)
{
    Harbour hub;
    hub.setup.SyncShowcaseHub(1, true, 0, 1, 0, true);
    const auto zBounds = [&](const char* name)
    {
        const auto* tf = hub.Component<Transform>(name);
        const auto data = ImportHarbour(hub.Component<MeshRenderer>(name)->meshPath);
        EXPECT_NEAR(tf->rotation.y, 0.f, .001f);
        float lo = std::numeric_limits<float>::max(), hi = std::numeric_limits<float>::lowest();
        for (const auto& v : data.vertices)
        {
            const float z = tf->position.z + v.position[2] * tf->scale.z;
            lo = (std::min)(lo, z);
            hi = (std::max)(hi, z);
        }
        return std::array{lo, hi};
    };
    const auto hero = zBounds("MMO_Hero_LocalChampion");
    const auto basin = zBounds("MMO_CentralFountain");
    EXPECT_GT(basin[0] - hero[1], .23f);
    for (auto name : {"MMO_TownSquarePlaza", "MMO_CourtyardMeadow"})
    {
        const auto* tf = hub.Component<Transform>(name);
        const auto data = ImportHarbour(hub.Component<MeshRenderer>(name)->meshPath);
        const float top = std::string_view(name) == "MMO_TownSquarePlaza" ? 0.f : -.025f;
        for (const auto& v : data.vertices)
        {
            EXPECT_NEAR(tf->position.y + v.position[1] * tf->scale.y, top, .0001f);
            EXPECT_GT(v.normal[1], .999f);
        }
    }
}

TEST(MmoShardhaven_BothViewsUseTheOwnedCameraAndFollowTheRealPlayer)
{
    Harbour hub;
    const auto* lens = hub.Component<Transform>("MMO_MainCamera");
    EXPECT_NEAR(lens->position.z, -28.f, .001f);
    hub.setup.SyncShowcaseHub(1, true, 0, 1, 0, true);
    const auto first = lens->position;
    EXPECT_TRUE(first.z < -10 && first.z > -15);
    EXPECT_TRUE(first.y > 5 && first.y < 8);
    hub.setup.SyncShowcaseHub(1, true, 8, 1, -1, true);
    const auto* hero = hub.Component<Transform>("MMO_Hero_LocalChampion");
    EXPECT_NEAR(hero->position.x, 8.f, .001f);
    EXPECT_NEAR(hero->position.z, -1.f, .001f);
    EXPECT_NEAR(lens->position.x, hero->position.x, .001f);
    EXPECT_GT(lens->position.y, first.y + 6.f);
    EXPECT_GT(lens->position.z, hero->position.z - 6.f);
    hub.setup.SyncShowcaseHub(1, true, 0, 1, 32, true);
    EXPECT_GT(lens->position.z, 30.f);
    hub.setup.SyncShowcaseHub(1, false, 0, 1, 0, true);
    EXPECT_NEAR(lens->position.z, -28.f, .001f);
    EXPECT_NEAR(lens->position.y, 15.f, .001f);
}
#endif
