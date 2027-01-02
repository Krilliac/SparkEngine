#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include <Spark/Version.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace
{
    constexpr char VesperBody[] = "Assets/Models/Racing/Vesper/vesper_body.obj";
    constexpr char VesperCabin[] = "Assets/Models/Racing/Vesper/vesper_cabin.obj";
} // namespace

// Keep the actual OBJ/MTL import and assembled wheel-contact check available without ImGui, a GPU or Jolt.
TEST(Wave13Racing_VesperMeshMaterialsAndGroundContact)
{
    using Point = std::array<float, 3>;
    const auto loadPart = [](const char* asset, size_t expectedMaterials, const Point& scale, const Point& pivot)
    {
        Spark::Graphics::Detail::OBJStaticMeshData mesh;
        std::string error;
        const auto path = std::filesystem::path(SPARK_TEST_SOURCE_DIR) / asset;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(path, mesh, error));
        ASSERT_FALSE(mesh.vertices.empty());
        ASSERT_EQ(mesh.submeshes.size(), expectedMaterials);
        std::set<int> materials;
        size_t next = 0;
        for (const auto& range : mesh.submeshes)
        {
            EXPECT_TRUE(range.materialId >= 0);
            EXPECT_EQ(range.indexStart, next);
            EXPECT_TRUE(range.indexCount > 0 && range.indexCount % 3 == 0);
            next += range.indexCount;
            materials.insert(range.materialId);
        }
        EXPECT_EQ(next, mesh.indices.size());
        EXPECT_EQ(materials.size(), expectedMaterials);

        // Restore the two live entity transforms at heading zero, relative to the tire plane.
        for (auto& vertex : mesh.vertices)
        {
            for (size_t axis = 0; axis < 3; ++axis)
            {
                vertex.position[axis] = vertex.position[axis] * scale[axis] + pivot[axis];
            }
        }
        return mesh;
    };
    const auto body = loadPart(VesperBody, 8, {1.85f, 0.52f, 4.20f}, {0.0f, 0.42f, 0.0f});
    const auto cabin = loadPart(VesperCabin, 3, {1.38f, 0.40f, 1.95f}, {0.0f, 0.84f, -0.25f});
    const auto insideBody = [](const auto& vertex)
    {
        const auto& p = vertex.position;
        return std::abs(p[0]) <= 0.971f && p[1] >= -0.0001f && p[1] <= 1.20f && std::abs(p[2]) <= 2.101f;
    };
    EXPECT_TRUE(std::ranges::all_of(body.vertices, insideBody));
    EXPECT_TRUE(std::ranges::all_of(cabin.vertices, insideBody));
    EXPECT_TRUE(std::ranges::any_of(cabin.vertices, [](const auto& v) { return v.position[1] > 1.10f; }));

    // Both shoulders of the 0.16 m wide contact patch must touch the ground, at each of the four Jolt wheels.
    for (const float x : {-0.85f, 0.85f})
    {
        for (const float z : {-1.35f, 1.35f})
        {
            for (const float edge : {-0.08f, 0.08f})
            {
                const auto touches = [=](const auto& vertex)
                {
                    const auto& p = vertex.position;
                    return std::abs(p[0] - (x + edge)) < 0.0001f && std::abs(p[1]) < 0.0001f &&
                           std::abs(p[2] - z) < 0.0001f;
                };
                EXPECT_TRUE(std::ranges::any_of(body.vertices, touches));
            }
        }
    }
}

TEST(Wave6PublicSdkRacing_OnlyLocalAndPublicHeaders)
{
    namespace fs = std::filesystem;
    const fs::path root(SPARK_TEST_SOURCE_DIR);
    const auto source = root / "GameModules/SparkGameRacing/Source";
    ASSERT_TRUE(fs::is_directory(source));
    EXPECT_GE(Spark::GetSDKVersion(), 16u);
    size_t sdkIncludes = 0;
    for (const auto& entry : fs::recursive_directory_iterator(source))
    {
        const auto& file = entry.path();
        if (file.extension() != ".cpp" && file.extension() != ".h" && file.extension() != ".hpp")
            continue;
        std::ifstream input(file);
        ASSERT_TRUE(input.good());
        for (std::string line; std::getline(input, line);)
        {
            const auto first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] != '#')
                continue;
            const auto directive = line.find_first_not_of(" \t", first + 1);
            if (directive == std::string::npos || line.compare(directive, 7, "include") != 0)
                continue;
            const auto start = line.find_first_of("\"<", directive + 7);
            ASSERT_TRUE(start != std::string::npos);
            const auto end = line.find_first_of("\">", start + 1);
            ASSERT_TRUE(end != std::string::npos);
            const fs::path header = line.substr(start + 1, end - start - 1);
            if (line[start] == '<' && !header.has_parent_path())
                continue; // Standard library or the module helper's optional ImGui.
            ASSERT_FALSE(header.has_root_path() || std::ranges::find(header, "..") != header.end());
            if (fs::is_regular_file(root / "SparkSDK/Include" / header))
                ++sdkIncludes;
            else
                EXPECT_TRUE(fs::is_regular_file(source / header) || fs::is_regular_file(file.parent_path() / header));
        }
    }
    EXPECT_GT(sdkIncludes, 0u);
}

#if defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS)
#include "RacingPhysicsTestWorld.h"
#include "Engine/ECS/Components.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Physics/PhysicsBody.h"
#include "../GameModules/SparkGameRacing/Source/AI/RacingAIDriver.h"
#include "../GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingEngineSystems.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingRaceFlow.h"
#include "../GameModules/SparkGameRacing/Source/Race/RacingRaceManager.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#include "../GameModules/SparkGameRacing/Source/Vehicle/RacingVehicleSystem.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativePhysics.h>

namespace
{
    constexpr float Tick = 1.0f / 60.0f;

    // Exercise the same legacy save lookup as MOD380. The fixture owns its directory.
    struct RaceContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
        Spark::ISaveService* service = nullptr;
        Spark::ISaveService* GetSaveService() override { return service; }
        Spark::ITemplateSceneService* GetTemplateSceneService() override { return nullptr; }
    };

    struct Circuit
    {
        RacingPhysicsTestWorld physics;
        World world;
        RaceContext context;
        Racing::RacingTrackSystem track;
        Racing::RacingVehicleSystem cars;
        Racing::RacingRaceManager race;
        Racing::RacingAIDriver ai;
        Racing::RacingCameraSystem camera;
        Racing::RacingEngineSystems services;

        bool Start()
        {
            if (!physics.ready)
                return false;
            context.SetPhysics(physics.physics.get());
            context.SetWorld(&world);
            return track.Initialize(&context) && Racing::SetupRaceRoster({cars, track, race, ai}, &context) &&
                   camera.Initialize(&context);
        }

        void Shutdown()
        {
            services.Shutdown();
            camera.Shutdown();
            ai.Shutdown();
            race.Shutdown();
            cars.Shutdown();
            track.Shutdown();
        }

        ~Circuit() { Shutdown(); }

        void Drive(int frames, float throttle, float steering = 0.0f)
        {
            cars.ApplyInput(throttle, 0.0f, steering, false, false);
            for (int i = 0; i < frames; ++i)
                cars.FixedUpdate(Tick);
        }

        const PhysicsBody* Body(std::string_view name) const
        {
            for (const auto& body : physics.physics->GetBodies())
                if (body->GetName() == name)
                    return body.get();
            return nullptr;
        }

        std::vector<EntityID> Named(std::string_view name)
        {
            std::vector<EntityID> entities;
            for (auto id : world.GetEntitiesWith<NameComponent>())
                if (world.GetComponent<NameComponent>(id)->name == name)
                    entities.push_back(id);
            return entities;
        }

        template <class T> T& Component(std::string_view name)
        {
            const auto found = Named(name);
            ASSERT_EQ(found.size(), 1u);
            auto* component = world.GetComponent<T>(found.front());
            ASSERT_TRUE(component != nullptr);
            return *component;
        }
    };

    void ExpectSingleGateEntry(Circuit& c, Racing::RacingTrackSystem& track)
    {
        c.Drive(60, 0.0f);
        track.TakeCheckpointCrossings();
        const auto& gate = track.GetCurrentTrack().checkpoints.at(1);
        const auto id = c.cars.GetPlayerVehicle()->id;
        ASSERT_TRUE(c.cars.SetVehiclePose(id, {gate.x + 10.0f, gate.y, gate.z, -1.57079633f}));
        c.Drive(180, 1.0f);
        EXPECT_LT(c.cars.GetPlayerVehicle()->positionX, gate.x - 5.0f);
        const auto entries = track.TakeCheckpointCrossings();
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries.front().vehicleId, id);
        EXPECT_EQ(entries.front().checkpointIndex, gate.index);
        EXPECT_TRUE(track.TakeCheckpointCrossings().empty());
    }

    struct ThrowingSave final : Spark::ISaveService
    {
        bool called = false;
        bool Save(const std::string&, World&, const Spark::SaveMetadata&,
                  const std::unordered_map<std::string, std::string>&) override
        {
            called = true;
            throw std::runtime_error("Serializer failed");
        }
        bool Load(const std::string&, World&, std::unordered_map<std::string, std::string>&,
                  const CustomStateValidator&) override
        {
            return false;
        }
        std::vector<Spark::SaveMetadata> GetSaveSlots() const override { return {}; }
        bool SaveExists(const std::string&) const override { return false; }
        const std::string& GetSaveDirectory() const noexcept override
        {
            static const std::string directory;
            return directory;
        }
    };

    struct SaveDirectory
    {
        Spark::SaveSystem& saves = Spark::SaveSystem::GetInstance();
        const std::string previous = saves.GetSaveDirectory();
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("spark-wave6-racing-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const bool created = std::filesystem::create_directory(path);

        ~SaveDirectory()
        {
            saves.SetSaveDirectory(previous);
            std::error_code ec;
            if (created)
                std::filesystem::remove_all(path, ec);
        }
    };
} // namespace

TEST(Wave6PublicSdkRacing_RejectsMissingJoltWorld)
{
    RaceContext context;
    Racing::RacingVehicleSystem cars;
    EXPECT_FALSE(cars.Initialize(&context));
    EXPECT_EQ(cars.CreateVehicle("Unbound", Racing::VehicleType::Kart, true, {}), 0u);
    EXPECT_EQ(cars.GetStepCount(), 0u);
}

TEST(Wave6PublicSdkRacing_SixOffsetChassisHaveFullExtentsAndVehicleMass)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    ASSERT_TRUE(Spark::NativePhysics(*c.physics.physics).HasJoltBackend());
    ASSERT_EQ(c.cars.GetVehicleCount(), 6u);
    for (const auto& car : c.cars.GetVehicles())
    {
        const auto* body = c.Body("Racing_Vehicle_" + std::to_string(car.id));
        ASSERT_TRUE(body != nullptr);
        EXPECT_TRUE(c.cars.HasChassis(car.id));
        EXPECT_EQ(body->GetEntityID(), car.id);
        EXPECT_NEAR(body->GetMass(), car.baseStats.weight, 0.01f);
        const auto& shape = body->GetDesc().shape;
        EXPECT_TRUE(shape.type == CollisionShapeType::OffsetCenterOfMass);
        EXPECT_EQ(shape.dimensions.x, 1.8f);
        EXPECT_EQ(shape.dimensions.y, 0.6f);
        EXPECT_EQ(shape.dimensions.z, 4.2f);
        EXPECT_EQ(shape.localOffset.y, -0.3f);
    }
}

TEST(Wave6PublicSdkRacing_RoadWallsAndSensorsAreDistinctJoltBodies)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    const auto* road = c.Body("Racing_Road_" + std::to_string(static_cast<int>(Racing::SurfaceType::Asphalt)));
    const auto* wall = c.Body("Racing_Barrier_0");
    const auto* gate = c.Body("Racing_CheckpointGate_0");
    ASSERT_TRUE(road && wall && gate);
    EXPECT_TRUE(road->GetDesc().shape.type == CollisionShapeType::Mesh);
    EXPECT_FALSE(road->GetDesc().shape.indices.empty());
    EXPECT_EQ(road->GetMaterial().friction, 1.0f);
    EXPECT_FALSE(wall->GetDesc().isTrigger);
    EXPECT_EQ(wall->GetDesc().shape.dimensions.x, 1.0f);
    EXPECT_EQ(wall->GetMaterial().restitution, 0.1f);
    EXPECT_TRUE(gate->GetDesc().isTrigger);
    EXPECT_EQ(gate->GetDesc().collisionGroup, CollisionLayers::Trigger);
    EXPECT_EQ(gate->GetDesc().shape.dimensions.x, 32.0f);
    EXPECT_EQ(gate->GetDesc().shape.dimensions.z, Racing::RacingTrackSystem::kGateDepth);
    EXPECT_EQ(c.track.GetCheckpointGateCount(), 4u);
}

TEST(Wave6PublicSdkRacing_FixedStepSettlesAndAccelerates)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    c.cars.FixedUpdate(0.0f);
    c.cars.FixedUpdate(-Tick);
    c.Drive(120, 0.0f);
    const auto start = *c.cars.GetPlayerVehicle();
    EXPECT_LT(start.speed, 1.0f);
    c.Drive(210, 1.0f);
    const auto& car = *c.cars.GetPlayerVehicle();
    EXPECT_EQ(c.cars.GetStepCount(), 330u);
    EXPECT_NEAR(c.physics.physics->GetTimeStep(), Tick, 1.0e-6f);
    EXPECT_GT(car.speed, 40.0f);
    EXPECT_GT(car.rpm, 1000.0f);
    EXPECT_GT(car.positionZ - start.positionZ, 20.0f);
    EXPECT_NEAR(car.positionY, 0.0f, 0.25f);
}

TEST(Wave6PublicSdkRacing_SteeringChangesChassisHeading)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    c.Drive(105, 1.0f);
    const float initial = c.cars.GetPlayerVehicle()->heading;
    c.Drive(50, 0.7f, 0.65f);
    EXPECT_GT(std::abs(c.cars.GetPlayerVehicle()->heading - initial), 0.1f);
}

TEST(Wave6PublicSdkRacing_GateEntryQueuesOnceAndExitDoesNotCount)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    ExpectSingleGateEntry(c, c.track);
}

TEST(Wave6PublicSdkRacing_HeadlessKeepsJoltVehiclesAndCheckpointContacts)
{
    Circuit c;
    c.context.headless = true;
    ASSERT_TRUE(c.Start());
    ASSERT_EQ(c.cars.GetVehicleCount(), 6u);
    ASSERT_EQ(c.track.GetCheckpointGateCount(), 4u);
    for (const auto& car : c.cars.GetVehicles())
    {
        EXPECT_TRUE(c.Named("Racing_VehicleBody_" + car.name).empty());
        EXPECT_TRUE(c.Named("Racing_VehicleCabin_" + car.name).empty());
    }
    ExpectSingleGateEntry(c, c.track);
}

TEST(Wave6PublicSdkRacing_StagedReplacementKeepsCheckpointTriggerAfterOutgoingShutdown)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    Racing::RacingTrackSystem replacement;
    ASSERT_TRUE(replacement.Initialize(&c.context));
    ASSERT_EQ(replacement.GetCheckpointGateCount(), 4u);

    // Reload commits only after the replacement has built its gates in the same physics world.
    c.track.Shutdown();
    ExpectSingleGateEntry(c, replacement);
    EXPECT_TRUE(c.track.TakeCheckpointCrossings().empty());
    replacement.Shutdown();
}

TEST(Wave6PublicSdkRacing_CandidateRollbackRestoresOutgoingCheckpointTrigger)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    Racing::RacingTrackSystem candidate;
    ASSERT_TRUE(candidate.Initialize(&c.context));
    ASSERT_EQ(candidate.GetCheckpointGateCount(), 4u);

    // A failed OnLoad tears down the candidate without reinitializing the outgoing track.
    candidate.Shutdown();
    ExpectSingleGateEntry(c, c.track);
    EXPECT_TRUE(candidate.TakeCheckpointCrossings().empty());
}

TEST(Wave6PublicSdkRacing_SunsetCircuitRoadAndKit)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    EXPECT_EQ(c.track.GetCurrentTrack().name, "Sunset Circuit");
    EXPECT_EQ(c.Named("Track_AsphaltSegment").size(), 24u);
    EXPECT_EQ(c.Named("Track_CheckpointArch").size(), 3u);
    EXPECT_EQ(c.Named("Track_TyreStack_Left").size(), 1u);
    EXPECT_EQ(c.Named("Track_Cone_Slick").size(), 2u);
    EXPECT_EQ(c.Component<MeshRenderer>("Track_StartGantry").meshPath, "Assets/Models/Racing/Kit/start_gantry.obj");
    EXPECT_EQ(c.Component<Transform>("Track_GrassTerrain").scale.x, 900.0f);
    EXPECT_NEAR(c.Component<Transform>("Track_StartGantry").position.x, 200.0f, 0.001f);
}

TEST(Wave6PublicSdkRacing_BothKerbsHaveRedAndWhiteHalfSegments)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    for (const auto side : {"Track_Kerb_Left", "Track_Kerb_Right"})
    {
        size_t red = 0, white = 0;
        for (auto id : c.Named(side))
        {
            const auto* mesh = c.world.GetComponent<MeshRenderer>(id);
            ASSERT_TRUE(mesh != nullptr);
            const auto& tint = mesh->baseColorTint;
            if (tint.x == 0.86f && tint.y == 0.22f && tint.z == 0.18f)
                ++red;
            if (tint.x == 0.95f && tint.y == 0.95f && tint.z == 0.93f)
                ++white;
        }
        EXPECT_EQ(red, 24u);
        EXPECT_EQ(white, 24u);
    }
}

TEST(Wave6PublicSdkRacing_AllSixTeamColoursAndCanopies)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    constexpr std::array<std::array<float, 3>, 6> colours = {{
        {0.16f, 0.54f, 0.96f},
        {0.95f, 0.72f, 0.16f},
        {0.18f, 0.78f, 0.42f},
        {0.68f, 0.32f, 0.92f},
        {0.14f, 0.80f, 0.86f},
        {0.90f, 0.22f, 0.20f},
    }};
    ASSERT_EQ(c.cars.GetVehicleCount(), colours.size());
    size_t i = 0;
    for (const auto& car : c.cars.GetVehicles())
    {
        const auto& body = c.Component<MeshRenderer>("Racing_VehicleBody_" + car.name);
        const auto& cabin = c.Component<MeshRenderer>("Racing_VehicleCabin_" + car.name);
        EXPECT_TRUE(body.visible && cabin.visible);
        EXPECT_EQ(body.meshPath, VesperBody);
        EXPECT_EQ(cabin.meshPath, VesperCabin);
        EXPECT_TRUE(body.materialPath.empty() && cabin.materialPath.empty());
        EXPECT_EQ(body.baseColorTint.w, 1.0f);
        EXPECT_EQ(cabin.baseColorTint.w, 1.0f);
        const auto& colour = colours[i++];
        EXPECT_EQ(body.baseColorTint.x, colour[0]);
        EXPECT_EQ(body.baseColorTint.y, colour[1]);
        EXPECT_EQ(body.baseColorTint.z, colour[2]);
        EXPECT_NEAR(cabin.baseColorTint.x, colour[0] * 0.35f + 0.12f, 0.0001f);
        EXPECT_NEAR(cabin.baseColorTint.y, colour[1] * 0.35f + 0.14f, 0.0001f);
        EXPECT_NEAR(cabin.baseColorTint.z, colour[2] * 0.35f + 0.18f, 0.0001f);
    }
}

TEST(Wave6PublicSdkRacing_VisualPairTracksJoltPoseAndVisibility)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    c.Drive(100, 1.0f);
    auto& car = *c.cars.GetPlayerVehicle();
    const auto& body = c.Component<Transform>("Racing_VehicleBody_Player");
    const auto& cabin = c.Component<Transform>("Racing_VehicleCabin_Player");
    EXPECT_NEAR(body.position.z, car.positionZ, 0.0001f);
    EXPECT_NEAR(body.position.y, car.positionY + 0.42f, 0.0001f);
    EXPECT_NEAR(body.rotation.y, car.heading * 57.2957795f, 0.0001f);
    EXPECT_EQ(body.scale.z, 4.20f);
    EXPECT_NEAR(cabin.position.x, car.positionX - 0.25f * std::sin(car.heading), 0.0001f);
    EXPECT_EQ(cabin.scale.y, 0.40f);
    EXPECT_EQ(body.scale.x, 1.85f);
    EXPECT_EQ(body.scale.y, 0.52f);
    EXPECT_EQ(cabin.scale.x, 1.38f);
    EXPECT_EQ(cabin.scale.z, 1.95f);

    const auto playerBody = c.Named("Racing_VehicleBody_Player");
    const auto playerCabin = c.Named("Racing_VehicleCabin_Player");
    const auto count = c.world.GetEntityCount();
    auto& bodyMesh = c.Component<MeshRenderer>("Racing_VehicleBody_Player");
    auto& cabinMesh = c.Component<MeshRenderer>("Racing_VehicleCabin_Player");
    bodyMesh.emissive = 0.25f;
    cabinMesh.emissive = 0.125f;
    const auto bodyTint = bodyMesh.baseColorTint;
    const auto cabinTint = cabinMesh.baseColorTint;
    const auto checkPair = [&](bool visible)
    {
        EXPECT_EQ(c.world.GetEntityCount(), count);
        EXPECT_TRUE(c.Named("Racing_VehicleBody_Player") == playerBody);
        EXPECT_TRUE(c.Named("Racing_VehicleCabin_Player") == playerCabin);
        const auto checkPart = [visible](const MeshRenderer& mesh, const char* path, float emissive, const auto& tint)
        {
            EXPECT_EQ(mesh.visible, visible);
            EXPECT_EQ(mesh.meshPath, path);
            EXPECT_TRUE(mesh.materialPath.empty());
            EXPECT_EQ(mesh.emissive, emissive);
            EXPECT_EQ(mesh.baseColorTint.x, tint.x);
            EXPECT_EQ(mesh.baseColorTint.y, tint.y);
            EXPECT_EQ(mesh.baseColorTint.z, tint.z);
            EXPECT_EQ(mesh.baseColorTint.w, tint.w);
        };
        checkPart(c.Component<MeshRenderer>("Racing_VehicleBody_Player"), VesperBody, 0.25f, bodyTint);
        checkPart(c.Component<MeshRenderer>("Racing_VehicleCabin_Player"), VesperCabin, 0.125f, cabinTint);
    };
    car.isActive = false;
    c.cars.Update(Tick);
    EXPECT_FALSE(c.Component<MeshRenderer>("Racing_VehicleBody_Player").visible);
    EXPECT_FALSE(c.Component<MeshRenderer>("Racing_VehicleCabin_Player").visible);
    checkPair(false);

    ASSERT_TRUE(c.cars.SetVehiclePose(car.id, {8.0f, 1.0f, 12.0f, 1.25f}));
    car.isActive = true;
    c.cars.Update(Tick);
    checkPair(true);
    const auto& restoredBody = c.Component<Transform>("Racing_VehicleBody_Player");
    const auto& restoredCabin = c.Component<Transform>("Racing_VehicleCabin_Player");
    EXPECT_NEAR(restoredBody.position.x, car.positionX, 0.0001f);
    EXPECT_NEAR(restoredBody.position.z, car.positionZ, 0.0001f);
    EXPECT_NEAR(restoredBody.rotation.y, car.heading * 57.2957795f, 0.0001f);
    EXPECT_NEAR(restoredCabin.position.x, car.positionX - 0.25f * std::sin(car.heading), 0.0001f);
    EXPECT_NEAR(restoredCabin.position.y, car.positionY + 0.84f, 0.0001f);
    EXPECT_NEAR(restoredCabin.position.z, car.positionZ - 0.25f * std::cos(car.heading), 0.0001f);
    EXPECT_NEAR(restoredCabin.rotation.y, restoredBody.rotation.y, 0.0001f);
}

TEST(Wave6PublicSdkRacing_MainCameraFollowsTargetAndChangesMode)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    c.camera.SetTarget(35.0f, 2.0f, 17.0f, 0.8f, 0.0f);
    c.camera.CycleMode();
    c.camera.Update(Tick);
    const auto& state = c.camera.GetState();
    const auto& pose = c.Component<Transform>("Racing_MainCamera");
    const auto& camera = c.Component<Camera>("Racing_MainCamera");
    EXPECT_TRUE(camera.isMainCamera);
    EXPECT_EQ(camera.nearPlane, 0.3f);
    EXPECT_EQ(camera.farPlane, 2000.0f);
    EXPECT_EQ(camera.fov, state.fov);
    EXPECT_EQ(pose.position.x, state.posX);
    EXPECT_EQ(pose.position.y, state.posY);
    EXPECT_EQ(pose.position.z, state.posZ);
    EXPECT_NEAR(pose.rotation.y, std::atan2(state.lookX - state.posX, state.lookZ - state.posZ) * 57.2957795f, 0.001f);
}

TEST(Wave6PublicSdkRacing_TrackSwitchRetiresOldKitAndGateContacts)
{
    Circuit c;
    ASSERT_TRUE(c.Start());
    const auto gantry = c.Named("Track_StartGantry");
    ASSERT_EQ(gantry.size(), 1u);
    c.Drive(30, 0.0f);
    c.track.LoadDemoTrack(1);
    EXPECT_FALSE(c.world.GetRegistry().valid(gantry.front()));
    EXPECT_EQ(c.track.GetCurrentTrack().name, "Mountain Pass");
    EXPECT_TRUE(c.track.TakeCheckpointCrossings().empty());
    EXPECT_GT(c.track.GetBarrierCount(), 0u);
    EXPECT_EQ(c.track.GetCheckpointGateCount(), c.track.GetCheckpointCount());
    EXPECT_EQ(c.physics.physics->GetBodies().size(), c.track.GetColliderCount() + c.track.GetCheckpointCount() + 6u);
}

TEST(Wave6PublicSdkRacing_LegacySaveSystemRestoresRaceAndChassis)
{
    SaveDirectory temp;
    ASSERT_TRUE(temp.created);
    Circuit c;
    ASSERT_TRUE(c.Start());
    temp.saves.SetFileCache(nullptr);
    ASSERT_TRUE(temp.saves.Initialize(temp.path.string()));
    c.context.SetSaveSystem(&temp.saves);
    ASSERT_TRUE(c.services.Initialize(&c.context, &c.cars, &c.track, &c.race, &c.ai, &c.camera));
    EXPECT_TRUE(Spark::NativeDiagnostics::ResolveSaveService(&c.context) == &temp.saves);
    c.world.CreateEntity("Persistent spectator");
    const auto saved = *c.cars.GetPlayerVehicle();
    const auto entityCount = c.world.GetEntityCount();
    const auto nova = c.Component<MeshRenderer>("Racing_VehicleBody_Nova").baseColorTint;
    ASSERT_EQ(c.services.SaveRaceData("grid"), "Race data saved to slot: grid");
    c.cars.ClearVehicles();
    c.track.LoadDemoTrack(1);
    ASSERT_EQ(c.services.LoadRaceData("grid"), "Race data loaded from slot: grid");
    EXPECT_EQ(c.track.GetCurrentTrack().id, 1u);
    ASSERT_EQ(c.cars.GetVehicleCount(), 6u);
    ASSERT_TRUE(c.cars.GetPlayerVehicle() != nullptr);
    EXPECT_EQ(c.cars.GetPlayerVehicle()->positionX, saved.positionX);
    EXPECT_TRUE(c.cars.HasChassis(saved.id));
    EXPECT_TRUE(c.race.GetRacer(saved.id) != nullptr);
    EXPECT_EQ(c.world.GetEntityCount(), entityCount);
    EXPECT_EQ(c.Component<MeshRenderer>("Racing_VehicleBody_Nova").baseColorTint.x, nova.x);
    c.Shutdown();
    EXPECT_EQ(c.world.GetEntityCount(), 1u);
    EXPECT_EQ(c.Named("Persistent spectator").size(), 1u);
}

TEST(Wave6PublicSdkRacing_SaveExceptionRestoresPresentationAndLeavesJoltIntact)
{
    ThrowingSave failure;
    Circuit c;
    ASSERT_TRUE(c.Start());
    c.context.service = &failure;
    ASSERT_TRUE(c.services.Initialize(&c.context, &c.cars, &c.track, &c.race, &c.ai, &c.camera));
    const auto count = c.world.GetEntityCount();
    const auto* chassis = c.Body("Racing_Vehicle_1");
    ASSERT_TRUE(chassis != nullptr);
    EXPECT_EQ(c.services.SaveRaceData("grid"), "Failed to save race data to slot: grid");
    EXPECT_TRUE(failure.called);
    EXPECT_EQ(c.world.GetEntityCount(), count);
    EXPECT_EQ(c.Named("Track_AsphaltSegment").size(), 24u);
    EXPECT_EQ(c.Named("Racing_VehicleBody_Player").size(), 1u);
    EXPECT_EQ(c.Named("Racing_MainCamera").size(), 1u);
    EXPECT_TRUE(c.Body("Racing_Vehicle_1") == chassis);
}

TEST(Wave6PublicSdkRacing_RacingCameraLeavesExistingHostCameraUntouched)
{
    World world;
    struct VisibleHost final : EngineContext
    {
        bool IsHeadless() const override { return false; }
    } context;
    context.SetWorld(&world);
    const auto resident = world.CreateEntity("Resident");
    world.AddComponent<Transform>(resident).position.x = -45.0f;
    world.AddComponent<Camera>(resident).isMainCamera = true;
    world.GetComponent<Camera>(resident)->fov = 53.0f;
    Racing::RacingCameraSystem camera;
    ASSERT_TRUE(camera.Initialize(&context));
    camera.SetTarget(24.0f, 3.0f, 0.0f, 0.0f, 150.0f);
    camera.Update(Tick);
    // A foreign main lens takes precedence even while Racing tracks the target.
    ASSERT_EQ(world.GetEntityCount(), 1u);
    ASSERT_TRUE(world.GetRegistry().valid(resident));
    ASSERT_TRUE(world.GetComponent<Transform>(resident) && world.GetComponent<Camera>(resident));
    EXPECT_TRUE(world.GetComponent<Camera>(resident)->isMainCamera);
    EXPECT_EQ(world.GetComponent<Camera>(resident)->fov, 53.0f);
    EXPECT_EQ(world.GetComponent<Transform>(resident)->position.x, -45.0f);
    EXPECT_EQ(camera.GetState().targetX, 24.0f);

    // When the host yields the main slot, Racing must publish its own pose and lens.
    world.GetComponent<Camera>(resident)->isMainCamera = false;
    camera.Update(Tick);
    const auto found = Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(world, "Racing_MainCamera");
    ASSERT_EQ(found.size(), 1u);
    const auto id = static_cast<EntityID>(found.front());
    ASSERT_TRUE(id != resident);
    ASSERT_TRUE(world.GetComponent<Transform>(id) && world.GetComponent<Camera>(id));
    EXPECT_TRUE(world.GetComponent<Camera>(id)->isMainCamera);
    EXPECT_EQ(world.GetComponent<Transform>(id)->position.x, camera.GetState().posX);
    EXPECT_EQ(world.GetComponent<Camera>(id)->fov, camera.GetCurrentFOV());

    // Reclaiming the host lens must retire the owned camera before shutdown.
    ASSERT_TRUE(world.GetRegistry().valid(resident));
    ASSERT_TRUE(world.GetComponent<Camera>(resident) != nullptr);
    EXPECT_FALSE(world.GetComponent<Camera>(resident)->isMainCamera);
    world.GetComponent<Camera>(resident)->isMainCamera = true;
    camera.Update(Tick);
    EXPECT_FALSE(world.GetRegistry().valid(id));
    EXPECT_EQ(world.GetEntityCount(), 1u);
    camera.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), 1u);
    ASSERT_TRUE(world.GetRegistry().valid(resident));
    ASSERT_TRUE(world.GetComponent<Transform>(resident) && world.GetComponent<Camera>(resident));
    EXPECT_EQ(world.GetComponent<Camera>(resident)->fov, 53.0f);
    EXPECT_EQ(world.GetComponent<Transform>(resident)->position.x, -45.0f);
    EXPECT_TRUE(world.GetComponent<Camera>(resident)->isMainCamera);
}

TEST(Wave6PublicSdkRacing_TeardownPreservesReplacementWorld)
{
    World replacement;
    Circuit c;
    ASSERT_TRUE(c.Start());
    const size_t count = c.world.GetEntityCount();
    for (size_t i = 0; i < count; ++i)
        replacement.CreateEntity("Resident");
    c.context.SetWorld(&replacement);
    c.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), count);
    EXPECT_TRUE(c.physics.physics->GetBodies().empty());
}

TEST(Wave6PublicSdkRacing_ShutdownRemovesOnlyRaceEntitiesAndAllBodies)
{
    Circuit c;
    const auto resident = c.world.CreateEntity("Resident");
    ASSERT_TRUE(c.Start());
    c.Drive(20, 0.0f);
    c.Shutdown();
    EXPECT_EQ(c.world.GetEntityCount(), 1u);
    EXPECT_TRUE(c.world.GetRegistry().valid(resident));
    EXPECT_TRUE(c.physics.physics->GetBodies().empty());
    EXPECT_EQ(c.track.GetCheckpointGateCount(), 0u);
    EXPECT_TRUE(c.track.TakeCheckpointCrossings().empty());
    EXPECT_EQ(c.cars.GetVehicleCount(), 0u);
}
#endif
