// Load the shipped meshes through the runtime OBJ reader. Exercise the live track owner without a renderer.
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#include "../GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.h"
#include <Spark/NativeDiagnostics.h>
#ifdef SPARK_TEST_HAS_PHYSICS
#include "RacingPhysicsTestWorld.h"
#include "../GameModules/SparkGameRacing/Source/Vehicle/RacingVehicleSystem.h"
#endif
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace Sunreach
{
    using Data = Spark::Graphics::Detail::OBJStaticMeshData;
    constexpr char Panorama[] = "Assets/Textures/Racing/Sunreach/daybreak.png";
    std::string ModelPath(std::string_view name)
    {
        return "Assets/Models/Racing/Sunreach/" + std::string(name) + ".obj";
    }

    Data Import(std::string_view name)
    {
        Data data;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(
            std::filesystem::path(SPARK_TEST_SOURCE_DIR) / ModelPath(name), data, error));
        ASSERT_TRUE(!data.indices.empty() && data.indices.size() % 3 == 0);
        ASSERT_TRUE(std::all_of(data.indices.begin(), data.indices.end(),
                                [&](uint32_t i) { return i < data.vertices.size(); }));
        return data;
    }
} // namespace Sunreach

TEST(Wave16Sunreach_ImportsCompletePaletteRangesAndPanoramaInEngineCoordinates)
{
    for (const auto* name : {"daybreak", "ridge", "woodlands", "sunreach", "sunset", "pass", "crossover", "summit",
                             "switchback", "festival"})
    {
        const auto mesh = Sunreach::Import(name);
        std::set<int> materials;
        size_t cursor = 0;
        for (const auto& part : mesh.submeshes)
        {
            ASSERT_TRUE(part.materialId >= 0 && materials.insert(part.materialId).second);
            ASSERT_EQ(static_cast<size_t>(part.indexStart), cursor);
            ASSERT_TRUE(part.indexCount > 0 && part.indexCount % 3 == 0);
            cursor += part.indexCount;
        }
        EXPECT_EQ(cursor, mesh.indices.size());
        EXPECT_TRUE(materials.size() >= 4 && materials.size() <= 32);
        EXPECT_TRUE(mesh.indices.size() / 3 <= 10000);
    }

    const auto sky = Sunreach::Import("daybreak");
    bool top = false, bottom = false;
    for (const auto& point : sky.vertices)
    {
        const auto& p = point.position;
        const auto& uv = point.texCoord;
        ASSERT_TRUE(point.normal[1] < -.99f);
        ASSERT_TRUE(std::hypot(p[0], p[2]) > 800);
        top |= p[1] > 800 && uv[1] == 0;
        bottom |= p[1] < -120 && uv[1] == 1;
        // The loader flips V. A reversed panorama puts the sun under the track.
        ASSERT_TRUE(std::abs(uv[1] - (840 - p[1]) / 970) < .0001f);
    }
    EXPECT_TRUE(top && bottom);
    EXPECT_TRUE(std::filesystem::is_regular_file(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / Sunreach::Panorama));
    const auto letters = Sunreach::Import("sunreach");
    EXPECT_TRUE(std::all_of(letters.vertices.begin(), letters.vertices.end(),
                            [](const auto& vertex)
                            {
                                const auto& p = vertex.position;
                                return std::abs(p[0]) < 3.5f && p[1] > 5.85f && p[1] < 6.75f && p[2] < -.44f &&
                                       p[2] > -.50f && vertex.normal[2] < -.99f;
                            }));
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace Sunreach
{
    struct RaceView final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    template <class T> const T& Unique(World& world, std::string_view name)
    {
        const T* component = nullptr;
        for (auto id : world.GetEntitiesWith<NameComponent>())
        {
            if (world.GetComponent<NameComponent>(id)->name == name)
            {
                ASSERT_TRUE(component == nullptr);
                component = world.GetComponent<T>(id);
                ASSERT_TRUE(component != nullptr);
            }
        }
        ASSERT_TRUE(component != nullptr);
        return *component;
    }

    // Look up actual painted triangles at a world-space sample, including the slope on Mountain Pass.
    bool PaintedAt(const Data& mesh, float x, float z, float height)
    {
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]].position;
            const auto& b = mesh.vertices[mesh.indices[i + 1]].position;
            const auto& c = mesh.vertices[mesh.indices[i + 2]].position;
            auto edge = [&](const auto& p, const auto& q)
            { return (q[2] - p[2]) * (x - p[0]) - (q[0] - p[0]) * (z - p[2]); };
            const float wa = edge(b, c), wb = edge(c, a), wc = edge(a, b);
            const float sum = wa + wb + wc;
            if (wa >= -.00001f && wb >= -.00001f && wc >= -.00001f && sum > .0001f &&
                std::abs((a[1] * wa + b[1] * wb + c[1] * wc) / sum - height) < .0003f)
            {
                return true;
            }
        }
        return false;
    }
} // namespace Sunreach

TEST(Wave16Sunreach_GridHazardAndSurfacePaintMatchLiveQueries)
{
    World world;
    Sunreach::RaceView view;
    view.SetWorld(&world);
    Racing::RacingTrackSystem track;
    ASSERT_TRUE(track.Initialize(&view));
    constexpr std::array<const char*, 3> paths{"sunset", "pass", "crossover"};
    for (uint32_t route = 0; route < paths.size(); ++route)
    {
        track.LoadDemoTrack(route);
        const auto paint = Sunreach::Import(paths[route]);
        EXPECT_EQ(Sunreach::Unique<MeshRenderer>(world, "Track_SunreachPaint").meshPath,
                  Sunreach::ModelPath(paths[route]));
        const auto& start = track.GetWaypoint(0);
        const auto& next = track.GetWaypoint(1);
        const float heading = std::atan2(next.x - start.x, next.z - start.z);
        const float grade = (next.y - start.y) / std::hypot(next.x - start.x, next.z - start.z);
        const auto stripeAt = [&](float across, float offset, float lift)
        {
            const float x = start.x + across * std::cos(heading) + offset * std::sin(heading);
            const float z = start.z - across * std::sin(heading) + offset * std::cos(heading);
            const float height = start.y + lift + grade * std::max(offset, 0.f);
            return Sunreach::PaintedAt(paint, x, z, height);
        };
        for (float lane : {-2.25f, 2.25f})
        {
            for (float offset : {2.24f, -3.76f, -9.76f})
            {
                EXPECT_TRUE(stripeAt(lane, offset, .032f));
            }
            // The front pair straddles the flat apron and the climb. Check both sides
            // of the seam and the amber caps as well as the white crossbar.
            for (float side : {-1.f, 1.f})
            {
                for (float offset : {-1.6f, -.2f, .2f, 1.6f})
                {
                    EXPECT_TRUE(stripeAt(lane + side * 1.24f, offset, .031f));
                }
                EXPECT_TRUE(stripeAt(lane + side * .92f, 2.25f, .034f));
            }
        }
        if (route == 0)
        {
            // The iridescent ring and the acceleration arrows must stay inside their gameplay triggers.
            std::set<int> marked;
            for (const auto& part : paint.submeshes)
            {
                const auto& kd = part.diffuseColor;
                const bool oil = std::abs(kd[0] * 255 - 55) < .01f && std::abs(kd[2] * 255 - 93) < .01f;
                const bool speed = std::abs(kd[0] * 255 - 172) < .01f && std::abs(kd[2] * 255 - 49) < .01f;
                if (!oil && !speed)
                {
                    continue;
                }
                for (size_t i = part.indexStart; i < part.indexStart + part.indexCount; ++i)
                {
                    const auto& p = paint.vertices[paint.indices[i]].position;
                    const int id = track.CheckHazard(p[0], p[2]);
                    ASSERT_TRUE(id >= 0);
                    const auto& hazard = track.GetCurrentTrack().hazards.at(static_cast<size_t>(id));
                    ASSERT_TRUE(hazard.type ==
                                (oil ? Racing::TrackHazard::Type::OilSlick : Racing::TrackHazard::Type::SpeedBoost));
                    marked.insert(id);
                }
            }
            EXPECT_EQ(marked.size(), size_t{2});
        }
        if (route == 1)
        {
            for (uint32_t segment = 3; segment <= 6; ++segment)
            {
                const auto& a = track.GetWaypoint(segment);
                const auto& b = track.GetWaypoint(segment + 1);
                for (float t : {.25f, .75f})
                {
                    const float x = a.x + t * (b.x - a.x), z = a.z + t * (b.z - a.z);
                    const auto surface = track.GetSurfaceAt(x, z);
                    EXPECT_EQ(Sunreach::PaintedAt(paint, x, z, a.y + t * (b.y - a.y) + .027f),
                              surface == Racing::SurfaceType::Dirt || surface == Racing::SurfaceType::Gravel);
                }
            }
        }
    }
    track.Shutdown();
}

TEST(Wave16Sunreach_StagesClearOfCentrelineAndReleasesOnlyOwnedEntities)
{
    World original, replacement;
    const auto host = original.CreateEntity("Host");
    Sunreach::RaceView view;
    view.SetWorld(&original);
    Racing::RacingTrackSystem track;
    ASSERT_TRUE(track.Initialize(&view));
    constexpr std::array<const char*, 3> landmarks{"summit", "switchback", "festival"};
    for (uint32_t route = 0; route < landmarks.size(); ++route)
    {
        track.LoadDemoTrack(route);
        EXPECT_EQ(original.GetEntityCount(), track.GetKitEntityCount() + 1);
        EXPECT_EQ(track.GetLiveKitPropCount(), track.GetKitEntityCount());
        EXPECT_EQ(track.GetColliderCount(), size_t{0});
        const auto& gate = Sunreach::Unique<Transform>(original, "Track_StartGantry");
        const auto& sign = Sunreach::Unique<Transform>(original, "Track_SunreachWordmark");
        EXPECT_NEAR(sign.position.x, gate.position.x, .0001f);
        EXPECT_NEAR(sign.position.y, gate.position.y, .0001f);
        EXPECT_NEAR(sign.position.z, gate.position.z, .0001f);
        EXPECT_NEAR(gate.rotation.y - sign.rotation.y, 180.f, .001f);
        const auto& sky = Sunreach::Unique<MeshRenderer>(original, "Track_SunreachSky");
#ifdef _WIN32
        EXPECT_EQ(sky.materialPath, std::string(Sunreach::Panorama));
#else
        EXPECT_TRUE(sky.materialPath.empty());
#endif
        EXPECT_FALSE(sky.castShadows);
        for (const auto* name : {"Track_SunreachLandmarks", "Track_SunreachForest", "Track_SunreachRidge"})
        {
            const auto& transform = Sunreach::Unique<Transform>(original, name);
            const auto& renderer = Sunreach::Unique<MeshRenderer>(original, name);
            const std::string_view key = name;
            const auto* model = key == "Track_SunreachLandmarks" ? landmarks[route]
                                : key == "Track_SunreachForest"  ? "woodlands"
                                                                 : "ridge";
            EXPECT_EQ(renderer.meshPath, Sunreach::ModelPath(model));
            EXPECT_TRUE(renderer.visible && !renderer.castShadows && renderer.materialPath.empty());
            const auto data = Sunreach::Import(model);
            ASSERT_TRUE(std::all_of(data.vertices.begin(), data.vertices.end(),
                                    [&](const auto& v)
                                    {
                                        const float x = v.position[0] * transform.scale.x + transform.position.x;
                                        const float z = v.position[2] * transform.scale.z + transform.position.z;
                                        return track.ProjectOntoTrack(x, z).lateralDistance > 20.f;
                                    }));
        }
    }
    view.SetWorld(&replacement);
    track.Update(0);
    EXPECT_EQ(original.GetEntityCount(), size_t{1});
    EXPECT_TRUE(original.GetRegistry().valid(host));
    const auto live = track.GetLiveKitPropCount();
    ASSERT_TRUE(live > 0 && live == replacement.GetEntityCount());
    view.headless = true;
    track.Update(0);
    EXPECT_EQ(replacement.GetEntityCount(), size_t{0});
    view.headless = false;
    track.Update(0);
    EXPECT_EQ(track.GetLiveKitPropCount(), live);
    track.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{0});
}

TEST(Wave16Sunreach_StationaryCameraRecoversAfterDemotion)
{
#ifdef SPARK_TEST_HAS_PHYSICS
    RacingPhysicsTestWorld physics;
    ASSERT_TRUE(physics.ready);
#endif
    World world;
    Sunreach::RaceView view;
    view.SetWorld(&world);
#ifdef SPARK_TEST_HAS_PHYSICS
    view.SetPhysics(physics.physics.get());
#endif
    Racing::RacingTrackSystem track;
    ASSERT_TRUE(track.Initialize(&view));
    const auto& grid = track.GetWaypoint(0);
#ifdef SPARK_TEST_HAS_PHYSICS
    Racing::RacingVehicleSystem cars;
    ASSERT_TRUE(cars.Initialize(&view));
    const auto car = cars.CreateVehicle("Grid", Racing::VehicleType::SportsCar, true, {grid.x, grid.y, grid.z, 0});
    ASSERT_TRUE(car != 0);
#endif
    Racing::RacingCameraSystem camera;
    ASSERT_TRUE(camera.Initialize(&view));
    camera.SetTarget(grid.x, grid.y, grid.z, 0.0f, 0.0f);
    constexpr float tick = 1.0f / 60.0f;
    camera.Update(tick);
    const auto unique = [&](std::string_view name)
    {
        const auto ids = Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(world, name);
        ASSERT_EQ(ids.size(), size_t{1});
        return static_cast<EntityID>(ids.front());
    };
    const auto start = unique("Track_StartGantry");
#ifdef SPARK_TEST_HAS_PHYSICS
    const auto body = unique("Racing_VehicleBody_Grid");
#endif
    const auto population = world.GetEntityCount();
    auto* lens = world.GetComponent<Camera>(unique("Racing_MainCamera"));
    ASSERT_TRUE(lens && lens->isMainCamera);
    const float fov = lens->fov;
    lens->isMainCamera = false;

    // No speed or mode change. A lens refresh must not mask the missing main camera.
    camera.Update(tick);
    const auto recovered = unique("Racing_MainCamera");
    ASSERT_TRUE(Sunreach::Unique<Camera>(world, "Racing_MainCamera").isMainCamera);
    EXPECT_EQ(Sunreach::Unique<Camera>(world, "Racing_MainCamera").fov, fov);
    camera.Update(tick);
    EXPECT_TRUE(unique("Racing_MainCamera") == recovered);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    EXPECT_EQ(world.GetEntityCount(), population);
    EXPECT_TRUE(unique("Track_StartGantry") == start);
#ifdef SPARK_TEST_HAS_PHYSICS
    EXPECT_TRUE(unique("Racing_VehicleBody_Grid") == body);
    ASSERT_TRUE(cars.GetPlayerVehicle() != nullptr);
    EXPECT_EQ(cars.GetPlayerVehicle()->id, car);
    cars.Shutdown();
#endif
    camera.Shutdown();
    track.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}
#endif
