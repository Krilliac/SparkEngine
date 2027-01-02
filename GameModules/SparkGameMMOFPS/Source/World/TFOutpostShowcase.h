/**
 * @file TFOutpostShowcase.h
 * @brief Live 3D Tactical Outpost & Sanctuary Haven ECS vista backdrop + overview camera helper.
 *
 * Stages visual-only Transform + MeshRenderer props and a main ECS Camera (`TF_MainCamera`) on the
 * flat Sanctuary Haven plateau (`Y = kTFSanctuaryPadY = 24.0f`, northwest staging wing clear of all
 * spawn pads and terminals) so windowed client launches display a rich 3D combined-arms outpost
 * and Sanctuary spire vista even before joining a remote server.
 *
 * Determinism & headless safety:
 *  - Strictly gated on `hasLocalPlayer && engine && !engine->IsHeadless() && engine->GetWorld()`.
 *  - Adds ZERO physics/collision bodies (`TFWorldCollision` and `TerrainHeightAt` are untouched).
 *  - Tracks the owning `::World*` and destroys 100% of owned entities on `Clear()` / teardown
 *    without touching any replacement/foreign `::World`.
 */
#pragma once

#include <Spark/IEngineContext.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeTypes.h>

#include "World/TFSanctuaryZone.h"
#include "TFOutpostCamera.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Terrafront
{
    namespace OutpostShowcaseDetail
    {
        inline uint64_t NextShowcaseNonce()
        {
            static std::atomic<uint64_t> s_nextNonce{0};
            return ++s_nextNonce;
        }

        inline std::string TfShowcaseModelAsset(std::string_view category, std::string_view stem)
        {
            std::string path("Assets/");
            path += "Models/";
            if (!category.empty())
            {
                path += "MMOFPS/";
                path.append(category);
                path.push_back('/');
            }
            path.append(stem);
            path += ".obj";
            return path;
        }
    } // namespace OutpostShowcaseDetail

    class TFOutpostShowcase
    {
      public:
        TFOutpostShowcase() = default;
        ~TFOutpostShowcase() = default;

        static void ComputeLookAtEulerDegrees(const DirectX::XMFLOAT3& eye, const DirectX::XMFLOAT3& target,
                                              float& outPitchDeg, float& outYawDeg)
        {
            const auto angles = OutpostShowcaseDetail::LookAt(eye.x, eye.y, eye.z, target.x, target.y, target.z);
            outPitchDeg = angles.pitch;
            outYawDeg = angles.yaw;
        }

        static void ComputeOverviewPose(double timeSec, DirectX::XMFLOAT3& outEye, DirectX::XMFLOAT3& outTarget)
        {
            const auto view = OutpostShowcaseDetail::Overview(timeSec, kTFSanctuaryPadY);
            outEye = {view.eyeX, view.eyeY, view.eyeZ};
            outTarget = {view.targetX, view.targetY, view.targetZ};
        }

        // Game-thread only. Camera handoffs leave the permanent kit in place.
        void Sync(Spark::IEngineContext* engine, bool hasLocalPlayer, double timeSec = 0.0, bool arrival = false)
        {
            if (!hasLocalPlayer || !engine || engine->IsHeadless())
            {
                Clear();
                return;
            }
            ::World* world = engine->GetWorld();
            if (!world)
            {
                Clear();
                return;
            }

            if (m_showcaseWorld != nullptr && m_showcaseWorld != world)
            {
                Clear();
            }

            const bool worldAlive = (m_showcaseWorld == world) && m_showcaseWorldAlive && *m_showcaseWorldAlive;
            const bool anchorValid = worldAlive && IsOwnedEntityValid(*world, m_holoTreeEntity);
            if (!m_built || !anchorValid)
            {
                Build(world);
            }
            if (!m_built)
            {
                return;
            }

            SyncCamera(*world, timeSec);
            SyncArrival(*world, arrival && m_cameraEntity != UINT32_MAX, timeSec);

            if (IsOwnedEntityValid(*world, m_holoTreeEntity))
            {
                const float phase = OutpostShowcaseDetail::Phase(timeSec);
                const float pulse = 0.65f + 0.20f * std::sin(phase * 2.0f);
                Spark::NativeDiagnostics::WorldSetMeshEmissive(*world, m_holoTreeEntity, pulse);
            }
        }

        void Clear(Spark::IEngineContext* engine = nullptr)
        {
            (void)engine;
            if (m_showcaseWorld != nullptr && m_showcaseWorldAlive && *m_showcaseWorldAlive && m_showcaseNonce != 0)
            {
                for (const uint32_t rawId : m_entities)
                {
                    Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_showcaseWorld, rawId, m_showcaseNonce);
                }
            }
            m_showcaseWorld = nullptr;
            m_showcaseWorldAlive.reset();
            m_showcaseLifetimeToken.reset();
            m_showcaseNonce = 0;
            m_entities.clear();
            m_arrival.fill(UINT32_MAX);
            m_cameraEntity = UINT32_MAX;
            m_holoTreeEntity = UINT32_MAX;
            m_built = false;
        }

        bool IsBuilt() const { return m_built; }
        size_t EntityCount() const { return m_entities.size(); }
        // Game-thread snapshot, allocation-free. The lifetime flag guards the non-owning World pointer.
        // Includes a camera only while its nonce probe still belongs to this showcase.
        size_t OwnedEntityCount() const
        {
            if (!m_showcaseWorld || !m_showcaseWorldAlive || !*m_showcaseWorldAlive || m_showcaseNonce == 0)
            {
                return 0;
            }
            return static_cast<size_t>(std::count_if(m_entities.begin(), m_entities.end(), [this](uint32_t id)
                                                     { return IsOwnedEntityValid(*m_showcaseWorld, id); }));
        }
        uint32_t CameraEntity() const { return m_cameraEntity; }
        ::World* OwningWorld() const { return m_showcaseWorld; }

        // The welcome can arrive between the world tick and this frame's draw.
        bool IsArrivalEntity(const ::World& world, uint32_t id) const
        {
            return m_showcaseWorld == &world && std::find(m_arrival.begin(), m_arrival.end(), id) != m_arrival.end() &&
                   IsOwnedEntityValid(world, id);
        }

      private:
        bool IsOwnedEntityValid(const ::World& world, uint32_t rawId) const
        {
            if (rawId == UINT32_MAX || m_showcaseNonce == 0)
            {
                return false;
            }
            return Spark::NativeDiagnostics::WorldIsOwnedByNonce(world, rawId, m_showcaseNonce);
        }

        void SyncCamera(::World& world, double timeSec)
        {
            const bool hasHostCamera = Spark::NativeDiagnostics::WorldHasForeignMainCamera(world, m_showcaseNonce);
            if (m_cameraEntity != UINT32_MAX && (hasHostCamera || !IsOwnedEntityValid(world, m_cameraEntity) ||
                                                 !Spark::NativeDiagnostics::WorldHasCamera(world, m_cameraEntity)))
            {
                Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(world, m_cameraEntity, m_showcaseNonce);
                std::erase(m_entities, m_cameraEntity);
                m_cameraEntity = UINT32_MAX;
            }
            if (hasHostCamera)
            {
                return;
            }

            DirectX::XMFLOAT3 eye{}, target{};
            ComputeOverviewPose(timeSec, eye, target);
            float pitchDeg = 0.0f;
            float yawDeg = 0.0f;
            ComputeLookAtEulerDegrees(eye, target, pitchDeg, yawDeg);
            const float pos[3] = {eye.x, eye.y, eye.z};
            const float rotDeg[3] = {pitchDeg, yawDeg, 0.0f};
            if (m_cameraEntity != UINT32_MAX)
            {
                const float scale[3] = {1.0f, 1.0f, 1.0f};
                Spark::NativeDiagnostics::WorldSetTransform(world, m_cameraEntity, pos, rotDeg, scale);
                return;
            }

            if (const auto token = m_showcaseLifetimeToken.lock())
            {
                m_cameraEntity = Spark::NativeDiagnostics::WorldCreateCameraEntity(
                    world, "TF_MainCamera", pos, rotDeg, OutpostShowcaseDetail::OverviewFov, 0.3f, 6000.0f, true);
                if (m_cameraEntity != UINT32_MAX)
                {
                    Spark::NativeDiagnostics::WorldAttachOwnerProbe(world, m_cameraEntity, m_showcaseNonce, token);
                    m_entities.push_back(m_cameraEntity);
                }
            }
        }

        // Only the onboarding overview owns the ferry, painted touchdown deck and distant ring.
        // As with the camera, a reassigned entity must never be moved or destroyed by this stage.
        void SyncArrival(::World& world, bool enabled, double timeSec)
        {
            using Bridge = Spark::NativeDiagnostics;
            if (!enabled)
            {
                for (auto& id : m_arrival)
                {
                    if (id == UINT32_MAX)
                    {
                        continue;
                    }
                    Bridge::WorldDestroyOwnedByNonce(world, id, m_showcaseNonce);
                    std::erase(m_entities, id);
                    id = UINT32_MAX;
                }
                return;
            }

            const float t = OutpostShowcaseDetail::Phase(timeSec);
            auto stage = [&](uint32_t& id, std::string_view name, std::string_view mesh, float x, float y, float z,
                             float yaw, float scale, float emissive, bool animated)
            {
                bool fresh = false;
                if (!IsOwnedEntityValid(world, id))
                {
                    if (id != UINT32_MAX)
                    {
                        // A surviving prop with a new owner keeps its identity until the next entry.
                        if (Bridge::WorldIsEntityValid(world, id))
                        {
                            return;
                        }
                        std::erase(m_entities, id);
                        id = UINT32_MAX;
                    }
                    const auto token = m_showcaseLifetimeToken.lock();
                    if (!token)
                    {
                        return;
                    }
                    id = Bridge::WorldCreateEntity(world, name);
                    if (id == UINT32_MAX)
                    {
                        return;
                    }
                    Bridge::WorldAttachOwnerProbe(world, id, m_showcaseNonce, token);
                    m_entities.push_back(id);
                    fresh = true;
                }
                if (fresh || animated)
                {
                    const float pos[3]{x, y, z};
                    const float rot[3]{0.0f, yaw, 0.0f};
                    const float size[3]{scale, scale, scale};
                    Bridge::WorldSetTransform(world, id, pos, rot, size);
                }
                if (fresh)
                {
                    constexpr float neutral[4]{1, 1, 1, 1};
                    Bridge::WorldSetMeshProperties(world, id, mesh, "", neutral, emissive, true, false);
                }
            };
            stage(m_arrival[0], "TF_Arrival_Apron", "Assets/Models/MMOFPS/Relay/apron.obj", 246.0f, kTFSanctuaryPadY,
                  3840.0f, 0.0f, 1.0f, 0.18f, false);
            stage(m_arrival[1], "TF_Arrival_Highline", "Assets/Models/MMOFPS/Relay/highline.obj", 303.2f,
                  kTFSanctuaryPadY, 3959.5f, 21.8014f, 1.0f, 0.27f, false);
            stage(m_arrival[2], "TF_Arrival_Meridian", "Assets/Models/MMOFPS/Relay/meridian.obj",
                  266.5f + 0.8f * std::sin(t * 0.24f), kTFSanctuaryPadY + 12.0f + 0.38f * std::sin(t * 0.56f), 3813.0f,
                  5.0f + 1.8f * std::sin(t * 0.16f), 1.04f, 0.22f, true);
        }

        void Build(::World* world)
        {
            if (!world)
            {
                return;
            }

            Clear();

            m_showcaseWorld = world;
            m_showcaseNonce = OutpostShowcaseDetail::NextShowcaseNonce();
            m_showcaseWorldAlive = std::make_shared<bool>(true);
            const Spark::NativeWorldLifetimeToken token =
                Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_showcaseWorldAlive);
            m_showcaseLifetimeToken = token;

            auto spawnProp = [&](const char* name, const std::string& meshPath, const DirectX::XMFLOAT3& pos,
                                 float yawDeg, const DirectX::XMFLOAT3& scale, const DirectX::XMFLOAT4& tint,
                                 float emissive = 0.0f) -> uint32_t
            {
                const uint32_t rawId = Spark::NativeDiagnostics::WorldCreateEntity(*world, name);
                const float posArr[3] = {pos.x, pos.y, pos.z};
                const float rotArr[3] = {0.0f, yawDeg, 0.0f};
                const float scaleArr[3] = {scale.x, scale.y, scale.z};
                const float tintArr[4] = {tint.x, tint.y, tint.z, tint.w};
                Spark::NativeDiagnostics::WorldSetTransform(*world, rawId, posArr, rotArr, scaleArr);
                Spark::NativeDiagnostics::WorldSetMeshProperties(*world, rawId, meshPath, "", tintArr, emissive, true,
                                                                 true);
                Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, rawId, m_showcaseNonce, token);
                m_entities.push_back(rawId);
                return rawId;
            };

            constexpr float kPadY = kTFSanctuaryPadY; // 24.0 m flat Sanctuary Haven plateau

            // Tactical Outpost Staging Apron & Command Courtyard Deck (Assets/Models/Plane.obj).
            const std::string planeMesh = OutpostShowcaseDetail::TfShowcaseModelAsset("", "Plane");
            spawnProp("TF_Outpost_StagingApron", planeMesh, {246.0f, kPadY + 0.02f, 3840.0f}, 0.0f,
                      {72.0f, 1.0f, 80.0f}, {0.31f, 0.35f, 0.41f, 1.0f});
            spawnProp("TF_Outpost_CommandDeck", planeMesh, {262.0f, kPadY + 0.05f, 3826.0f}, 0.0f, {28.0f, 1.0f, 28.0f},
                      {0.42f, 0.47f, 0.54f, 1.0f});

            // Sanctuary Haven Command Landmarks (plaza core spire, holo trees, spawn pad, uplink terminal).
            spawnProp("TF_Outpost_SanctuarySpire", "Assets/Models/MMOFPS/buildings/sanc_plaza_core.obj",
                      {280.0f, kPadY, 3868.0f}, 0.0f, {0.85f, 0.85f, 0.85f}, {0.72f, 0.86f, 1.0f, 1.0f}, 0.30f);
            m_holoTreeEntity =
                spawnProp("TF_Outpost_HoloTree_West", "Assets/Models/MMOFPS/buildings/sanc_holo_tree.obj",
                          {258.0f, kPadY, 3824.0f}, 15.0f, {1.0f, 1.0f, 1.0f}, {0.42f, 0.88f, 1.0f, 1.0f}, 0.75f);
            spawnProp("TF_Outpost_HoloTree_East", "Assets/Models/MMOFPS/buildings/sanc_holo_tree.obj",
                      {270.0f, kPadY, 3842.0f}, -25.0f, {1.0f, 1.0f, 1.0f}, {0.50f, 0.92f, 0.96f, 1.0f}, 0.75f);
            spawnProp("TF_Outpost_SpawnPad", "Assets/Models/MMOFPS/buildings/sanc_spawn_pad.obj",
                      {256.0f, kPadY - 0.80f, 3812.0f}, 0.0f, {1.15f, 1.0f, 1.15f}, {0.58f, 0.80f, 1.0f, 1.0f}, 0.45f);
            spawnProp("TF_Outpost_CommandTerminal", "Assets/Models/MMOFPS/buildings/sanc_terminal.obj",
                      {261.0f, kPadY, 3818.0f}, 150.0f, {1.0f, 1.0f, 1.0f}, {0.70f, 0.86f, 1.0f, 1.0f}, 0.50f);

            // Combined-Arms Tactical Outpost Architecture (warpgate, cap tower, outpost tower, comms relay,
            //    barracks, landing pad).
            spawnProp("TF_Outpost_WarpgateArch", "Assets/Models/MMOFPS/buildings/warpgate_auc.obj",
                      {246.0f, kPadY + 0.52f, 3882.0f}, 16.0f, {0.82f, 0.82f, 0.82f}, {0.66f, 0.78f, 0.98f, 1.0f},
                      0.22f);
            spawnProp("TF_Outpost_CaptureTower", "Assets/Models/MMOFPS/buildings/cap_tower.obj",
                      {272.0f, kPadY, 3858.0f}, -25.0f, {1.0f, 1.0f, 1.0f}, {0.84f, 0.78f, 0.64f, 1.0f}, 0.18f);
            spawnProp("TF_Outpost_WatchTower",
                      OutpostShowcaseDetail::TfShowcaseModelAsset("buildings", "outpost_tower"),
                      {224.0f, kPadY + 0.02f, 3846.0f}, 35.0f, {2.3f, 2.3f, 2.3f}, {0.76f, 0.78f, 0.82f, 1.0f});
            spawnProp("TF_Outpost_HeavyCommsRelay",
                      OutpostShowcaseDetail::TfShowcaseModelAsset("buildings", "comms_relay"), {220.0f, kPadY, 3864.0f},
                      40.0f, {1.0f, 1.0f, 1.0f}, {0.68f, 0.76f, 0.88f, 1.0f}, 0.15f);
            spawnProp("TF_Outpost_GarrisonBarracks",
                      OutpostShowcaseDetail::TfShowcaseModelAsset("buildings", "barracks"), {227.0f, kPadY, 3826.0f},
                      68.0f, {1.0f, 1.0f, 1.0f}, {0.74f, 0.72f, 0.68f, 1.0f});
            spawnProp("TF_Outpost_DropshipLandingPad",
                      OutpostShowcaseDetail::TfShowcaseModelAsset("buildings", "landing_pad"), {244.0f, kPadY, 3854.0f},
                      14.0f, {1.0f, 1.0f, 1.0f}, {0.60f, 0.65f, 0.72f, 1.0f});

            // Frontline Logistics Kit (vehicle pad, deployable barricades, field comms relay, supply drop pod).
            spawnProp("TF_Outpost_KitVehiclePad", "Assets/Models/MMOFPS/Kit/vehicle_pad.obj",
                      {253.0f, kPadY + 0.06f, 3833.0f}, -18.0f, {1.0f, 1.0f, 1.0f}, {0.86f, 0.88f, 0.92f, 1.0f});
            spawnProp("TF_Outpost_RoverOnPad", "Assets/Models/MMOFPS/Kit/field_rover.obj",
                      {253.0f, kPadY + 0.24f, 3833.0f}, -151.0f, {1, 1, 1}, {0.92f, 0.73f, 0.42f, 1});
            spawnProp("TF_Outpost_DepotRover", "Assets/Models/MMOFPS/Kit/field_rover.obj",
                      {267.2f, kPadY + 0.05f, 3820.5f}, 115.0f, {1.25f, 1.25f, 1.25f}, {0.46f, 0.74f, 1, 1});
            spawnProp("TF_Outpost_KitBarricade_A", "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
                      {246.5f, kPadY + 0.05f, 3820.5f}, -145.0f, {1.05f, 1.05f, 1.05f}, {0.92f, 0.76f, 0.36f, 1.0f});
            spawnProp("TF_Outpost_KitBarricade_B", "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
                      {250.5f, kPadY + 0.05f, 3819.5f}, -155.0f, {1.05f, 1.05f, 1.05f}, {0.92f, 0.76f, 0.36f, 1.0f});
            spawnProp("TF_Outpost_KitCommsRelay", "Assets/Models/MMOFPS/Kit/comms_relay.obj",
                      {265.0f, kPadY + 0.05f, 3835.0f}, -35.0f, {1.0f, 1.0f, 1.0f}, {0.58f, 0.84f, 0.98f, 1.0f}, 0.25f);
            spawnProp("TF_Outpost_KitSupplyDropPod", "Assets/Models/MMOFPS/Kit/supply_drop_pod.obj",
                      {238.5f, kPadY + 0.05f, 3837.5f}, 25.0f, {1.05f, 1.05f, 1.05f}, {0.94f, 0.60f, 0.26f, 1.0f},
                      0.20f);

            // Faction Garrison Squad & Colossus Exo-Frame (distinct faction/class tints).
            spawnProp("TF_Outpost_ColossusExo", OutpostShowcaseDetail::TfShowcaseModelAsset("characters", "colossus"),
                      {250.5f, kPadY + 0.06f, 3835.5f}, -155.0f, {1.08f, 1.08f, 1.08f}, {0.42f, 0.64f, 0.98f, 1.0f});
            spawnProp("TF_Outpost_Soldier_MRA", "Assets/Models/MMOFPS/characters/soldier.obj",
                      {256.2f, kPadY + 0.06f, 3814.8f}, -150.0f, {1.05f, 1.05f, 1.05f}, {0.94f, 0.38f, 0.38f, 1.0f});
            spawnProp("TF_Outpost_Soldier_Sentry", "Assets/Models/MMOFPS/characters/soldier.obj",
                      {240.8f, kPadY + 0.06f, 3835.2f}, -130.0f, {1.05f, 1.05f, 1.05f}, {0.68f, 0.86f, 0.98f, 1.0f});
            spawnProp("TF_Outpost_Striker_HLX", "Assets/Models/MMOFPS/characters/char_striker.obj",
                      {248.2f, kPadY + 0.06f, 3822.4f}, -140.0f, {1.05f, 1.05f, 1.05f}, {0.76f, 0.48f, 0.96f, 1.0f});
            spawnProp("TF_Outpost_Bulwark_AUC", "Assets/Models/MMOFPS/characters/char_bulwark.obj",
                      {252.2f, kPadY + 0.06f, 3821.4f}, -152.0f, {1.08f, 1.08f, 1.08f}, {0.94f, 0.78f, 0.36f, 1.0f});

            // Layer the fortified approach, command roof and supply depot across the overview sightline.
            spawnProp("TF_Outpost_TwinBattery", "Assets/Models/MMOFPS/Kit/tf_twin_aa_turret_emplacement.obj",
                      {236.5f, kPadY + 0.05f, 3818.5f}, -125, {1.4f, 1.4f, 1.4f}, {1, 0.68f, 0.34f, 1}, 0.06f);
            spawnProp("TF_Outpost_BeaconPad", "Assets/Models/MMOFPS/Kit/tf_dropship_landing_beacon_pad.obj",
                      {271.5f, kPadY + 0.06f, 3813.5f}, -135, {1.18f, 1.18f, 1.18f}, {0.42f, 0.83f, 1, 1}, 0.16f);
            spawnProp("TF_Outpost_PhasedRadar", "Assets/Models/MMOFPS/Kit/tf_phased_radar_array.obj",
                      {254, kPadY + 0.05f, 3846}, -137, {2.5f, 2.5f, 2.5f}, {0.72f, 0.89f, 1, 1}, 0.11f);
            spawnProp("TF_Outpost_FieldPowerTurbine", "Assets/Models/MMOFPS/Kit/tf_field_power_turbine.obj",
                      {279.0f, kPadY + 0.05f, 3844.0f}, -125.0f, {1, 1, 1}, {1, 1, 1, 1});
            spawnProp("TF_Outpost_KitCommandBunker", "Assets/Models/MMOFPS/Kit/outpost_bunker.obj",
                      {236.0f, kPadY + 0.05f, 3842.0f}, -155.0f, {1.8f, 1.8f, 1.8f}, {0.86f, 0.94f, 0.72f, 1.0f});
            spawnProp("TF_Outpost_KitTurretWest", "Assets/Models/MMOFPS/Kit/defense_turret.obj",
                      {225.0f, kPadY + 0.05f, 3818.0f}, -155.0f, {1.6f, 1.6f, 1.6f}, {0.64f, 0.84f, 1.0f, 1.0f});
            spawnProp("TF_Outpost_KitTurretEast", "Assets/Models/MMOFPS/Kit/defense_turret.obj",
                      {278.0f, kPadY + 0.05f, 3831.0f}, -145.0f, {1.6f, 1.6f, 1.6f}, {1.0f, 0.72f, 0.40f, 1.0f});
            for (int index = 0; index < 5; ++index)
            {
                spawnProp("TF_Outpost_PerimeterWall", "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
                          {229.0f + index * 4.4f, kPadY + 0.05f, OutpostShowcaseDetail::PerimeterZ}, 180.0f,
                          {1.7f, 1.4f, 1.7f}, {0.78f, 0.86f, 0.66f, 1.0f});
            }
            spawnProp("TF_Outpost_EnergyGate", "Assets/Models/MMOFPS/Kit/energy_barrier.obj",
                      {254.0f, kPadY + 0.05f, OutpostShowcaseDetail::PerimeterZ}, 180.0f, {1.6f, 1.6f, 1.6f},
                      {0.42f, 0.82f, 1.0f, 1.0f}, 0.35f);
            for (int index = 0; index < 3; ++index)
            {
                spawnProp("TF_Outpost_SupplyDepotPod", "Assets/Models/MMOFPS/Kit/supply_drop_pod.obj",
                          {269.0f + index * 2.2f, kPadY + 0.05f, 3824.0f + index * 0.8f}, -150.0f,
                          {1.25f, 1.25f, 1.25f}, {1.0f, 0.70f, 0.40f, 1.0f});
            }
            m_built = true;
        }

        ::World* m_showcaseWorld{nullptr};
        std::shared_ptr<bool> m_showcaseWorldAlive;
        // Weak access shares the probes' token without keeping a destroyed World apparently alive.
        std::weak_ptr<void> m_showcaseLifetimeToken;
        uint64_t m_showcaseNonce{0};
        std::vector<uint32_t> m_entities;
        std::array<uint32_t, 3> m_arrival{UINT32_MAX, UINT32_MAX, UINT32_MAX};
        uint32_t m_cameraEntity{UINT32_MAX};
        uint32_t m_holoTreeEntity{UINT32_MAX};
        bool m_built{false};
    };
} // namespace Terrafront
