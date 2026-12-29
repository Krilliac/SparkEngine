/**
 * @file RacingVehicleSystem.cpp
 * @brief Racing vehicle roster, driver input latching, the shared fixed step, and persistence restore
 *
 * The Jolt chassis itself (construction, per-tick drive forces, pose read-back) lives in
 * RacingVehicleChassis.cpp.
 */

#include "RacingVehicleSystem.h"
#include "Engine/ECS/Components.h"
#include "Physics/PhysicsBody.h"
#include "Physics/PhysicsSystem.h"
#include "Physics/VehiclePhysics.h"
#include <Spark/ModuleLog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_set>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

namespace Racing
{
    RacingVehicleSystem::RacingVehicleSystem() = default;

    RacingVehicleSystem::~RacingVehicleSystem()
    {
        Shutdown();
    }

    bool RacingVehicleSystem::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;
        PhysicsSystem* physics = context ? context->GetPhysics() : nullptr;
        if (!physics || !physics->GetJoltSystem())
        {
            Spark::ModuleLog::Error(
                m_context, "Racing vehicle system needs the engine's live Jolt PhysicsSystem; none is available");
            Spark::ModuleLog::Error(m_context,
                                    "[Racing Vehicle] No live Jolt physics world: Racing vehicles cannot be simulated");
            return false;
        }

        m_physics = physics;
        m_stepCount = 0;
        m_initialized = true;
        Spark::ModuleLog::Info(m_context, "Racing vehicle system initialized on the shared Jolt world");
        Spark::ModuleLog::Info(m_context,
                               "[Racing Vehicle] Vehicle system initialized (Jolt vehicles, 6 vehicle types)");
        return true;
    }

    void RacingVehicleSystem::Update(float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        for (auto& vehicle : m_vehicles)
        {
            if (vehicle.isActive)
            {
                if (vehicle.boostTimer > 0.0f)
                {
                    vehicle.boostTimer = std::max(0.0f, vehicle.boostTimer - deltaTime);
                }
                vehicle.nitro = std::clamp(vehicle.nitro, 0.0f, 1.0f);
            }
            SyncVehicleVisual(vehicle);
        }
    }

    void RacingVehicleSystem::FixedUpdate(float fixedDeltaTime)
    {
        if (!m_initialized || !m_physics || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
        {
            return;
        }

        for (auto& vehicle : m_vehicles)
        {
            auto it = m_chassis.find(vehicle.id);
            if (vehicle.isActive && it != m_chassis.end())
            {
                DriveChassis(vehicle, it->second);
            }
        }

        // The Racing process's single physics step (module-driven stepping contract): one tick of the
        // engine fixed timestep, so the world advances in lockstep with the module's fixed update.
        if (m_physics->GetTimeStep() != fixedDeltaTime)
        {
            m_physics->SetTimeStep(fixedDeltaTime);
        }
        m_stepCount += m_physics->StepFixed(1, 1.0f);

        for (auto& vehicle : m_vehicles)
        {
            auto it = m_chassis.find(vehicle.id);
            if (vehicle.isActive && it != m_chassis.end())
            {
                ReadBackChassis(vehicle, it->second, fixedDeltaTime);
            }
            SyncVehicleVisual(vehicle);
        }
    }

    void RacingVehicleSystem::ClearVehicles()
    {
        DestroyAllVehicleVisuals();
        for (auto& [id, chassis] : m_chassis)
        {
            chassis.vehicle.reset();
            if (m_physics && chassis.body)
            {
                m_physics->RemoveBody(chassis.body);
            }
        }
        m_chassis.clear();
        m_vehicles.clear();
        m_nextId = 1;
    }

    void RacingVehicleSystem::Shutdown()
    {
        // Constraints go before their bodies, and both before the engine tears the world down.
        ClearVehicles();
        m_physics = nullptr;
        m_context = nullptr;
        m_initialized = false;
    }

    uint32_t RacingVehicleSystem::CreateVehicle(const std::string& name, VehicleType type, bool isPlayer,
                                                const VehiclePose& pose)
    {
        if (!m_initialized)
        {
            return 0;
        }

        VehicleInstance vehicle{};
        vehicle.id = m_nextId++;
        vehicle.name = name;
        vehicle.type = type;
        vehicle.baseStats = GetDefaultStats(type);
        vehicle.isPlayer = isPlayer;
        if (!BuildChassis(vehicle, pose, 0.0f))
        {
            Spark::ModuleLog::Error(m_context, "Racing vehicle {}: Jolt chassis creation failed", name.c_str());
            return 0;
        }
        const size_t liverySlot = isPlayer ? 0u : (1u + (m_vehicles.size() % 5u));
        m_vehicles.push_back(vehicle);
        CreateVehicleVisual(m_vehicles.back(), liverySlot);
        Spark::ModuleLog::Debug(m_context, "Racing vehicle created: {} (id={}, player={})", name.c_str(), vehicle.id,
                                isPlayer ? "yes" : "no");
        return vehicle.id;
    }

    void RacingVehicleSystem::RemoveVehicle(uint32_t id)
    {
        DestroyVehicleVisual(id);
        DestroyChassis(id);
        auto it =
            std::find_if(m_vehicles.begin(), m_vehicles.end(), [id](const VehicleInstance& v) { return v.id == id; });
        if (it != m_vehicles.end())
        {
            m_vehicles.erase(it);
        }
    }

    void RacingVehicleSystem::ApplyInput(float throttle, float brake, float steer, bool nitroPressed, bool driftPressed,
                                         float deltaTime)
    {
        VehicleInstance* player = GetPlayerVehicle();
        if (!player)
        {
            return;
        }

        ApplyInputInternal(*player, throttle, brake, steer, nitroPressed, driftPressed, deltaTime);
    }

    void RacingVehicleSystem::ApplyInputToVehicle(uint32_t vehicleId, float throttle, float brake, float steer,
                                                  bool nitroPressed, bool driftPressed, float deltaTime)
    {
        VehicleInstance* vehicle = GetVehicle(vehicleId);
        if (!vehicle || !vehicle->isActive)
        {
            return;
        }

        ApplyInputInternal(*vehicle, throttle, brake, steer, nitroPressed, driftPressed, deltaTime);
    }

    void RacingVehicleSystem::NeutralizeVehicle(uint32_t vehicleId)
    {
        VehicleInstance* vehicle = GetVehicle(vehicleId);
        if (!vehicle)
        {
            return;
        }

        DestroyChassis(vehicleId);
        vehicle->speed = 0.0f;
        vehicle->rpm = 0.0f;
        vehicle->steerAngle = 0.0f;
        vehicle->throttleInput = 0.0f;
        vehicle->brakeInput = 0.0f;
        vehicle->driftState = DriftState::None;
        vehicle->driftCharge = 0.0f;
        vehicle->boostTimer = 0.0f;
        vehicle->strandedTime = 0.0f;
    }

    bool RacingVehicleSystem::HasChassis(uint32_t vehicleId) const
    {
        return m_chassis.find(vehicleId) != m_chassis.end();
    }

    void RacingVehicleSystem::ApplyInputInternal(VehicleInstance& vehicle, float throttle, float brake, float steer,
                                                 bool nitroPressed, bool driftPressed, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        deltaTime = std::min(deltaTime, 0.1f);

        // Latch the command; the next fixed ticks hand it to the Jolt controller.
        vehicle.throttleInput = std::isfinite(throttle) ? std::clamp(throttle, 0.0f, 1.0f) : 0.0f;
        vehicle.brakeInput = std::isfinite(brake) ? std::clamp(brake, 0.0f, 1.0f) : 0.0f;
        steer = std::isfinite(steer) ? std::clamp(steer, -1.0f, 1.0f) : 0.0f;
        vehicle.steerAngle = steer;

        if (nitroPressed && vehicle.nitro > 0.0f)
        {
            vehicle.nitro = std::max(0.0f, vehicle.nitro - 0.6f * deltaTime);
            vehicle.boostTimer = std::max(vehicle.boostTimer, 0.5f);
        }

        UpdateDriftState(vehicle, steer, driftPressed, deltaTime);
    }

    VehicleInstance* RacingVehicleSystem::GetVehicle(uint32_t id)
    {
        auto it =
            std::find_if(m_vehicles.begin(), m_vehicles.end(), [id](const VehicleInstance& v) { return v.id == id; });
        return it != m_vehicles.end() ? &(*it) : nullptr;
    }

    const VehicleInstance* RacingVehicleSystem::GetVehicle(uint32_t id) const
    {
        auto it =
            std::find_if(m_vehicles.begin(), m_vehicles.end(), [id](const VehicleInstance& v) { return v.id == id; });
        return it != m_vehicles.end() ? &(*it) : nullptr;
    }

    bool RacingVehicleSystem::ValidateSnapshot(const std::vector<VehicleInstance>& vehicles)
    {
        // Snapshot values are fed straight into Jolt by RestoreState(), so they are bounded, not only finite.
        // Stats are never tuned at runtime (every vehicle is spawned with GetDefaultStats(type)), so a saved vehicle
        // must carry exactly its type's stats: a save cannot give a car another mass, torque or gearing. Positions
        // stay within a Jolt-safe world extent and speed within twice the governed top speed (nitro/drift boost adds
        // 30%, downhill runs a little more), well under the chassis body's linear velocity limit.
        constexpr float kMaxSnapshotCoordinate = 100000.0f; // metres from the world origin
        constexpr float kMaxSnapshotSpeedFactor = 2.0f;
        constexpr float kMaxSnapshotRpm = 20000.0f;       // Jolt engine RPM read-back never exceeds maxRPM
        constexpr float kMaxSnapshotBoostSeconds = 10.0f; // live boosts last at most 2 s (a full drift charge)

        const auto withinCoordinate = [](float value)
        { return std::isfinite(value) && std::fabs(value) <= kMaxSnapshotCoordinate; };
        const auto sameStats = [](const VehicleStats& a, const VehicleStats& b)
        {
            return a.maxSpeed == b.maxSpeed && a.acceleration == b.acceleration && a.handling == b.handling &&
                   a.braking == b.braking && a.weight == b.weight && a.durability == b.durability &&
                   a.driftBonus == b.driftBonus;
        };

        std::unordered_set<uint32_t> ids;
        ids.reserve(vehicles.size());
        size_t playerCount = 0;
        for (const VehicleInstance& vehicle : vehicles)
        {
            if (vehicle.id == 0 || vehicle.id == std::numeric_limits<uint32_t>::max() || vehicle.name.empty() ||
                vehicle.name.size() > 256 || vehicle.type >= VehicleType::Count ||
                vehicle.driftState >= DriftState::Count || vehicle.currentSurface >= SurfaceType::Count)
            {
                return false;
            }

            const VehicleStats& stats = vehicle.baseStats;
            if (!sameStats(stats, GetDefaultStats(vehicle.type)) || !withinCoordinate(vehicle.positionX) ||
                !withinCoordinate(vehicle.positionY) || !withinCoordinate(vehicle.positionZ) ||
                !withinCoordinate(vehicle.heading) || !std::isfinite(vehicle.speed) || vehicle.speed < 0.0f ||
                vehicle.speed > kMaxSnapshotSpeedFactor * stats.maxSpeed || !std::isfinite(vehicle.rpm) ||
                vehicle.rpm < 0.0f || vehicle.rpm > kMaxSnapshotRpm || !std::isfinite(vehicle.steerAngle) ||
                std::fabs(vehicle.steerAngle) > 1.0f || !std::isfinite(vehicle.driftCharge) ||
                vehicle.driftCharge < 0.0f || vehicle.driftCharge > 1.0f || !std::isfinite(vehicle.boostTimer) ||
                vehicle.boostTimer < 0.0f || vehicle.boostTimer > kMaxSnapshotBoostSeconds ||
                !std::isfinite(vehicle.nitro) || vehicle.nitro < 0.0f || vehicle.nitro > 1.0f ||
                !std::isfinite(vehicle.damage) || vehicle.damage < 0.0f || !ids.insert(vehicle.id).second)
            {
                return false;
            }
            playerCount += vehicle.isPlayer ? 1u : 0u;
            if (playerCount > 1)
            {
                return false;
            }
        }
        return true;
    }

    bool RacingVehicleSystem::RestoreState(const std::vector<VehicleInstance>& vehicles)
    {
        if (!m_initialized || !ValidateSnapshot(vehicles))
        {
            return false;
        }

        DestroyAllVehicleVisuals();
        while (!m_chassis.empty())
        {
            DestroyChassis(m_chassis.begin()->first);
        }

        m_vehicles = vehicles;
        uint32_t nextId = 1;
        size_t aiSlotIndex = 0;
        for (VehicleInstance& vehicle : m_vehicles)
        {
            nextId = std::max(nextId, vehicle.id + 1);
            vehicle.throttleInput = 0.0f;
            vehicle.brakeInput = 0.0f;
            vehicle.strandedTime = 0.0f;
            if (vehicle.isActive)
            {
                const VehiclePose pose{vehicle.positionX, vehicle.positionY, vehicle.positionZ, vehicle.heading};
                if (!BuildChassis(vehicle, pose, vehicle.speed))
                {
                    DestroyAllVehicleVisuals();
                    while (!m_chassis.empty())
                    {
                        DestroyChassis(m_chassis.begin()->first);
                    }
                    m_vehicles.clear();
                    return false;
                }
            }
            const size_t liverySlot = vehicle.isPlayer ? 0u : (1u + (aiSlotIndex++ % 5u));
            CreateVehicleVisual(vehicle, liverySlot);
        }
        m_nextId = nextId;
        return true;
    }

    VehicleInstance* RacingVehicleSystem::GetPlayerVehicle()
    {
        auto it =
            std::find_if(m_vehicles.begin(), m_vehicles.end(), [](const VehicleInstance& v) { return v.isPlayer; });
        return it != m_vehicles.end() ? &(*it) : nullptr;
    }

    VehicleStats RacingVehicleSystem::GetDefaultStats(VehicleType type)
    {
        switch (type)
        {
        case VehicleType::SportsCar:
            return {220.0f, 0.75f, 0.80f, 0.75f, 1300.0f, 100.0f, 1.0f};
        case VehicleType::MuscleCar:
            return {240.0f, 0.70f, 0.55f, 0.60f, 1600.0f, 120.0f, 0.8f};
        case VehicleType::SuperCar:
            return {300.0f, 0.85f, 0.75f, 0.80f, 1200.0f, 70.0f, 1.1f};
        case VehicleType::OffRoad:
            return {160.0f, 0.60f, 0.65f, 0.70f, 1800.0f, 150.0f, 0.7f};
        case VehicleType::Formula:
            return {280.0f, 0.90f, 0.95f, 0.90f, 700.0f, 50.0f, 1.2f};
        case VehicleType::Kart:
            return {120.0f, 0.95f, 0.85f, 0.65f, 300.0f, 60.0f, 1.5f};
        default:
            return {};
        }
    }

    float RacingVehicleSystem::GetSurfaceGrip(SurfaceType surface)
    {
        switch (surface)
        {
        case SurfaceType::Asphalt:
            return 1.0f;
        case SurfaceType::Dirt:
            return 0.65f;
        case SurfaceType::Grass:
            return 0.45f;
        case SurfaceType::Sand:
            return 0.35f;
        case SurfaceType::Ice:
            return 0.15f;
        case SurfaceType::Gravel:
            return 0.55f;
        default:
            return 1.0f;
        }
    }

    std::string RacingVehicleSystem::GetVehicleListString() const
    {
        std::string result = "Vehicles (" + std::to_string(m_vehicles.size()) + "):\n";
        for (const auto& v : m_vehicles)
        {
            result += "  [" + std::to_string(v.id) + "] " + v.name;
            result += " | Speed: " + std::to_string(static_cast<int>(v.speed)) + " km/h";
            result += " | Damage: " + std::to_string(static_cast<int>(v.damage));
            if (v.isPlayer)
            {
                result += " (PLAYER)";
            }
            result += "\n";
        }
        return result;
    }

    void RacingVehicleSystem::UpdateDriftState(VehicleInstance& vehicle, float steer, bool driftPressed, float dt)
    {
        float absSteer = std::abs(steer);

        switch (vehicle.driftState)
        {
        case DriftState::None:
            if (driftPressed && absSteer > 0.5f && vehicle.speed > 60.0f)
            {
                vehicle.driftState = DriftState::Initiating;
            }
            break;

        case DriftState::Initiating:
            vehicle.driftState = DriftState::Drifting;
            vehicle.driftCharge = 0.0f;
            break;

        case DriftState::Drifting:
            // Charge boost while drifting
            vehicle.driftCharge += vehicle.baseStats.driftBonus * dt;
            vehicle.driftCharge = std::min(vehicle.driftCharge, 1.0f);

            if (!driftPressed || vehicle.speed < 30.0f)
            {
                // Release drift — apply boost proportional to charge
                if (vehicle.driftCharge > 0.3f)
                {
                    vehicle.boostTimer = vehicle.driftCharge * 2.0f;
                    vehicle.driftState = DriftState::Boosting;
                }
                else
                {
                    vehicle.driftState = DriftState::None;
                }
                vehicle.driftCharge = 0.0f;
            }
            break;

        case DriftState::Boosting:
            if (vehicle.boostTimer <= 0.0f)
            {
                vehicle.driftState = DriftState::None;
            }
            break;

        case DriftState::Count:
            break;
        }
    }

    void RacingVehicleSystem::CreateVehicleVisual(const VehicleInstance& vehicle, size_t liverySlot)
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (m_visualWorld && m_visualWorld != world)
        {
            m_visualWorld = nullptr;
            m_vehicleVisuals.clear();
        }
        DestroyVehicleVisual(vehicle.id);
        if (!world)
        {
            return;
        }
        m_visualWorld = world;

        constexpr std::array<DirectX::XMFLOAT4, 6> kLiveries = {{
            {0.16f, 0.54f, 0.96f, 1.0f}, // Sapphire (player)
            {0.90f, 0.22f, 0.20f, 1.0f}, // Crimson
            {0.95f, 0.72f, 0.16f, 1.0f}, // Gold
            {0.18f, 0.78f, 0.42f, 1.0f}, // Emerald
            {0.68f, 0.32f, 0.92f, 1.0f}, // Violet
            {0.14f, 0.80f, 0.86f, 1.0f}, // Cyan
        }};
        const DirectX::XMFLOAT4 livery = kLiveries[vehicle.isPlayer ? 0u : (liverySlot % kLiveries.size())];
        const DirectX::XMFLOAT4 canopyTint{livery.x * 0.35f + 0.12f, livery.y * 0.35f + 0.14f, livery.z * 0.35f + 0.18f,
                                           1.0f};

        const std::string bodyName = "Racing_VehicleBody_" + vehicle.name;
        const EntityID bodyEntity = world->CreateEntity(bodyName.c_str());
        world->AddComponent<Transform>(bodyEntity,
                                       Transform{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.85f, 0.52f, 4.20f}});
        MeshRenderer& bodyMr = world->AddComponent<MeshRenderer>(bodyEntity);
        bodyMr.meshPath = "__spark_primitive_Cube.obj";
        bodyMr.baseColorTint = livery;

        const std::string cabinName = "Racing_VehicleCabin_" + vehicle.name;
        const EntityID cabinEntity = world->CreateEntity(cabinName.c_str());
        world->AddComponent<Transform>(cabinEntity,
                                       Transform{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.38f, 0.40f, 1.95f}});
        MeshRenderer& cabinMr = world->AddComponent<MeshRenderer>(cabinEntity);
        cabinMr.meshPath = "__spark_primitive_Cube.obj";
        cabinMr.baseColorTint = canopyTint;

        m_vehicleVisuals[vehicle.id] = {static_cast<uint32_t>(bodyEntity), static_cast<uint32_t>(cabinEntity)};
        SyncVehicleVisual(vehicle);
    }

    void RacingVehicleSystem::SyncVehicleVisual(const VehicleInstance& vehicle)
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world)
        {
            return;
        }
        if (m_visualWorld != world)
        {
            m_visualWorld = nullptr;
            m_vehicleVisuals.clear();
            return;
        }
        const auto it = m_vehicleVisuals.find(vehicle.id);
        if (it == m_vehicleVisuals.end())
        {
            return;
        }

        const float yawDeg = vehicle.heading * 57.2957795f;
        const float backX = -0.25f * std::sin(vehicle.heading);
        const float backZ = -0.25f * std::cos(vehicle.heading);

        const auto bodyEntity = static_cast<EntityID>(it->second.bodyEntity);
        if (world->GetRegistry().valid(bodyEntity))
        {
            if (auto* t = world->GetComponent<Transform>(bodyEntity))
            {
                t->position = {vehicle.positionX, vehicle.positionY + 0.42f, vehicle.positionZ};
                t->rotation = {0.0f, yawDeg, 0.0f};
            }
            if (auto* mr = world->GetComponent<MeshRenderer>(bodyEntity))
            {
                mr->visible = vehicle.isActive;
                mr->worldMatrixDirty = true;
            }
        }

        const auto cabinEntity = static_cast<EntityID>(it->second.cabinEntity);
        if (world->GetRegistry().valid(cabinEntity))
        {
            if (auto* t = world->GetComponent<Transform>(cabinEntity))
            {
                t->position = {vehicle.positionX + backX, vehicle.positionY + 0.84f, vehicle.positionZ + backZ};
                t->rotation = {0.0f, yawDeg, 0.0f};
            }
            if (auto* mr = world->GetComponent<MeshRenderer>(cabinEntity))
            {
                mr->visible = vehicle.isActive;
                mr->worldMatrixDirty = true;
            }
        }
    }

    void RacingVehicleSystem::DestroyVehicleVisual(uint32_t vehicleId)
    {
        const auto it = m_vehicleVisuals.find(vehicleId);
        if (it == m_vehicleVisuals.end())
        {
            return;
        }
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_visualWorld)
        {
            for (const uint32_t rawId : {it->second.bodyEntity, it->second.cabinEntity})
            {
                const auto entity = static_cast<EntityID>(rawId);
                if (world->GetRegistry().valid(entity))
                {
                    world->DestroyEntity(entity);
                }
            }
        }
        m_vehicleVisuals.erase(it);
        if (m_vehicleVisuals.empty())
        {
            m_visualWorld = nullptr;
        }
    }

    void RacingVehicleSystem::DestroyAllVehicleVisuals()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_visualWorld)
        {
            for (const auto& [id, vis] : m_vehicleVisuals)
            {
                for (const uint32_t rawId : {vis.bodyEntity, vis.cabinEntity})
                {
                    const auto entity = static_cast<EntityID>(rawId);
                    if (world->GetRegistry().valid(entity))
                    {
                        world->DestroyEntity(entity);
                    }
                }
            }
        }
        m_visualWorld = nullptr;
        m_vehicleVisuals.clear();
    }

    void RacingVehicleSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("Racing Vehicles"))
        {
            return;
        }

        ImGui::Text("Active Vehicles: %zu | Jolt chassis: %zu | Physics ticks: %llu", m_vehicles.size(),
                    m_chassis.size(), static_cast<unsigned long long>(m_stepCount));
        ImGui::Separator();

        for (const auto& v : m_vehicles)
        {
            std::string label = v.name + (v.isPlayer ? " (PLAYER)" : "");
            if (ImGui::TreeNode(label.c_str()))
            {
                ImGui::Text("Speed: %.1f km/h", v.speed);
                ImGui::Text("RPM: %.0f", v.rpm);
                ImGui::Text("Position: (%.1f, %.1f, %.1f)", v.positionX, v.positionY, v.positionZ);
                ImGui::Text("Heading: %.2f rad", v.heading);
                ImGui::Text("Damage: %.1f / %.1f", v.damage, v.baseStats.durability);
                ImGui::Text("Nitro: %.0f%%", v.nitro * 100.0f);
                ImGui::Text("Drift Charge: %.0f%%", v.driftCharge * 100.0f);
                ImGui::TreePop();
            }
        }
#endif
    }

} // namespace Racing
