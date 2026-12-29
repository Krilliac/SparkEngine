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

#include "Engine/ECS/Components.h"
#include "Spark/IEngineContext.h"
#include "World/TFSanctuaryZone.h"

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
        constexpr float kRadToDeg = 57.29577951308232f;

        struct TFShowcaseAliveSentinel
        {
            std::shared_ptr<bool> alive;

            explicit TFShowcaseAliveSentinel(std::shared_ptr<bool> flag) : alive(std::move(flag)) {}

            ~TFShowcaseAliveSentinel()
            {
                if (alive)
                {
                    *alive = false;
                }
            }
        };

        struct TFShowcaseOwnerTag
        {
            uint64_t nonce = 0;
        };

        struct TFShowcaseWorldProbe
        {
            std::shared_ptr<TFShowcaseAliveSentinel> sentinel;
        };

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
            const float dx = target.x - eye.x;
            const float dy = target.y - eye.y;
            const float dz = target.z - eye.z;
            const float horiz = std::hypot(dx, dz);
            outYawDeg = (horiz > 1.0e-6f) ? (std::atan2(dx, dz) * OutpostShowcaseDetail::kRadToDeg) : 0.0f;
            outPitchDeg = std::atan2(-dy, horiz) * OutpostShowcaseDetail::kRadToDeg;
        }

        static void ComputeOverviewPose(double timeSec, DirectX::XMFLOAT3& outEye, DirectX::XMFLOAT3& outTarget)
        {
            const float t = std::isfinite(timeSec) ? static_cast<float>(timeSec) : 0.0f;
            const float panX = (t > 0.0f) ? (4.0f * std::sin(t * 0.16f)) : 0.0f;
            const float panY = (t > 0.0f) ? (0.6f * std::sin(t * 0.24f)) : 0.0f;
            const float panZ = (t > 0.0f) ? (2.0f * (1.0f - std::cos(t * 0.16f))) : 0.0f;
            outEye = {236.0f + panX, 43.0f + panY, 3766.0f + panZ};
            outTarget = {264.0f, kTFSanctuaryPadY + 4.0f, 3846.0f};
        }

        void Sync(Spark::IEngineContext* engine, bool hasLocalPlayer, double timeSec = 0.0)
        {
            if (!hasLocalPlayer || !engine || engine->IsHeadless())
            {
                return;
            }
            ::World* world = engine->GetWorld();
            if (!world)
            {
                return;
            }

            if (m_showcaseWorld != nullptr && m_showcaseWorld != world)
            {
                Clear();
            }

            const bool worldAlive = (m_showcaseWorld == world) && m_showcaseWorldAlive && *m_showcaseWorldAlive;
            const bool anchorValid = worldAlive && IsOwnedEntityValid(*world, m_holoTreeEntity);
            const bool cameraValid =
                !m_ownsCamera || (worldAlive && IsOwnedEntityValid(*world, m_cameraEntity) &&
                                  world->GetComponent<Camera>(static_cast<EntityID>(m_cameraEntity)) != nullptr);

            if (!m_built || !worldAlive || !anchorValid || !cameraValid)
            {
                Build(world);
            }
            if (!m_built)
            {
                return;
            }

            if (m_ownsCamera && IsOwnedEntityValid(*world, m_cameraEntity))
            {
                DirectX::XMFLOAT3 eye{};
                DirectX::XMFLOAT3 target{};
                ComputeOverviewPose(timeSec, eye, target);
                float pitchDeg = 0.0f;
                float yawDeg = 0.0f;
                ComputeLookAtEulerDegrees(eye, target, pitchDeg, yawDeg);

                if (auto* camTr = world->GetComponent<Transform>(static_cast<EntityID>(m_cameraEntity)))
                {
                    camTr->position = eye;
                    camTr->rotation = {pitchDeg, yawDeg, 0.0f};
                }
            }

            if (IsOwnedEntityValid(*world, m_holoTreeEntity))
            {
                const float pulse = 0.65f + 0.20f * std::sin(static_cast<float>(timeSec) * 2.0f);
                if (auto* holoMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_holoTreeEntity)))
                {
                    holoMr->emissive = pulse;
                }
            }
        }

        void Clear(Spark::IEngineContext* engine = nullptr)
        {
            (void)engine;
            if (m_showcaseWorld != nullptr && m_showcaseWorldAlive && *m_showcaseWorldAlive && m_showcaseNonce != 0)
            {
                auto& reg = m_showcaseWorld->GetRegistry();
                for (const uint32_t rawId : m_entities)
                {
                    const auto entity = static_cast<EntityID>(rawId);
                    if (!reg.valid(entity))
                    {
                        continue;
                    }
                    const auto* tag = reg.try_get<OutpostShowcaseDetail::TFShowcaseOwnerTag>(entity);
                    if (tag != nullptr && tag->nonce == m_showcaseNonce)
                    {
                        m_showcaseWorld->DestroyEntity(entity);
                    }
                }
            }
            m_showcaseWorld = nullptr;
            m_showcaseWorldAlive.reset();
            m_showcaseNonce = 0;
            m_entities.clear();
            m_cameraEntity = UINT32_MAX;
            m_holoTreeEntity = UINT32_MAX;
            m_ownsCamera = false;
            m_built = false;
        }

        bool IsBuilt() const { return m_built; }
        size_t EntityCount() const { return m_entities.size(); }
        uint32_t CameraEntity() const { return m_cameraEntity; }
        ::World* OwningWorld() const { return m_showcaseWorld; }

      private:
        bool IsOwnedEntityValid(::World& world, uint32_t rawId) const
        {
            if (rawId == UINT32_MAX || m_showcaseNonce == 0)
            {
                return false;
            }
            const auto entity = static_cast<EntityID>(rawId);
            auto& reg = world.GetRegistry();
            if (!reg.valid(entity))
            {
                return false;
            }
            const auto* tag = reg.try_get<OutpostShowcaseDetail::TFShowcaseOwnerTag>(entity);
            return tag != nullptr && tag->nonce == m_showcaseNonce;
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
            auto sentinel = std::make_shared<OutpostShowcaseDetail::TFShowcaseAliveSentinel>(m_showcaseWorldAlive);

            auto tagOwnedEntity = [&](EntityID entity)
            {
                world->AddComponent<OutpostShowcaseDetail::TFShowcaseOwnerTag>(
                    entity, OutpostShowcaseDetail::TFShowcaseOwnerTag{m_showcaseNonce});
                world->AddComponent<OutpostShowcaseDetail::TFShowcaseWorldProbe>(
                    entity, OutpostShowcaseDetail::TFShowcaseWorldProbe{sentinel});
            };

            auto spawnProp = [&](const char* name, const std::string& meshPath, const DirectX::XMFLOAT3& pos,
                                 float yawDeg, const DirectX::XMFLOAT3& scale, const DirectX::XMFLOAT4& tint,
                                 float emissive = 0.0f) -> uint32_t
            {
                const EntityID entity = world->CreateEntity(name);
                world->AddComponent<Transform>(entity, Transform{pos, {0.0f, yawDeg, 0.0f}, scale});
                MeshRenderer& mr = world->AddComponent<MeshRenderer>(entity);
                mr.meshPath = meshPath;
                mr.baseColorTint = tint;
                mr.emissive = emissive;
                mr.visible = true;
                mr.worldMatrixDirty = true;
                mr.castShadows = true;
                tagOwnedEntity(entity);
                const auto rawId = static_cast<uint32_t>(entity);
                m_entities.push_back(rawId);
                return rawId;
            };

            // 1. Main Camera framing the Tactical Outpost Wing & Sanctuary Haven Plaza Spire
            //    (created only if the host/editor World does not already own a primary Camera).
            bool hasForeignMainCamera = false;
            {
                auto existingCameras = world->GetRegistry().view<Camera>();
                for (const auto existingEntity : existingCameras)
                {
                    if (!existingCameras.get<Camera>(existingEntity).isMainCamera)
                    {
                        continue;
                    }
                    const auto* tag =
                        world->GetRegistry().try_get<OutpostShowcaseDetail::TFShowcaseOwnerTag>(existingEntity);
                    if (tag != nullptr && tag->nonce == m_showcaseNonce)
                    {
                        continue;
                    }
                    hasForeignMainCamera = true;
                    break;
                }
            }

            if (!hasForeignMainCamera)
            {
                DirectX::XMFLOAT3 eye{};
                DirectX::XMFLOAT3 target{};
                ComputeOverviewPose(0.0, eye, target);
                float pitchDeg = 0.0f;
                float yawDeg = 0.0f;
                ComputeLookAtEulerDegrees(eye, target, pitchDeg, yawDeg);

                const EntityID camEntity = world->CreateEntity("TF_MainCamera");
                world->AddComponent<Transform>(camEntity, Transform{eye, {pitchDeg, yawDeg, 0.0f}, {1.0f, 1.0f, 1.0f}});
                Camera& cam = world->AddComponent<Camera>(camEntity);
                cam.fov = 60.0f;
                cam.nearPlane = 0.3f;
                cam.farPlane = 6000.0f;
                cam.isMainCamera = true;
                tagOwnedEntity(camEntity);
                m_cameraEntity = static_cast<uint32_t>(camEntity);
                m_ownsCamera = true;
                m_entities.push_back(m_cameraEntity);
            }

            constexpr float kPadY = kTFSanctuaryPadY; // 24.0 m flat Sanctuary Haven plateau

            // 2. Tactical Outpost Staging Apron & Command Courtyard Deck (Assets/Models/Plane.obj).
            const std::string planeMesh = OutpostShowcaseDetail::TfShowcaseModelAsset("", "Plane");
            spawnProp("TF_Outpost_StagingApron", planeMesh, {246.0f, kPadY + 0.02f, 3840.0f}, 0.0f,
                      {72.0f, 1.0f, 80.0f}, {0.31f, 0.35f, 0.41f, 1.0f});
            spawnProp("TF_Outpost_CommandDeck", planeMesh, {262.0f, kPadY + 0.05f, 3826.0f}, 0.0f, {28.0f, 1.0f, 28.0f},
                      {0.42f, 0.47f, 0.54f, 1.0f});

            // 3. Sanctuary Haven Command Landmarks (plaza core spire, holo trees, spawn pad, uplink terminal).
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

            // 4. Combined-Arms Tactical Outpost Architecture (warpgate, cap tower, outpost tower, comms relay,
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

            // 5. Frontline Logistics Kit (vehicle pad, deployable barricades, field comms relay, supply drop pod).
            spawnProp("TF_Outpost_KitVehiclePad", "Assets/Models/MMOFPS/Kit/vehicle_pad.obj",
                      {253.0f, kPadY + 0.06f, 3833.0f}, -18.0f, {1.0f, 1.0f, 1.0f}, {0.86f, 0.88f, 0.92f, 1.0f});
            spawnProp("TF_Outpost_KitBarricade_A", "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
                      {246.5f, kPadY + 0.05f, 3820.5f}, -145.0f, {1.05f, 1.05f, 1.05f}, {0.92f, 0.76f, 0.36f, 1.0f});
            spawnProp("TF_Outpost_KitBarricade_B", "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
                      {250.5f, kPadY + 0.05f, 3819.5f}, -155.0f, {1.05f, 1.05f, 1.05f}, {0.92f, 0.76f, 0.36f, 1.0f});
            spawnProp("TF_Outpost_KitCommsRelay", "Assets/Models/MMOFPS/Kit/comms_relay.obj",
                      {265.0f, kPadY + 0.05f, 3835.0f}, -35.0f, {1.0f, 1.0f, 1.0f}, {0.58f, 0.84f, 0.98f, 1.0f}, 0.25f);
            spawnProp("TF_Outpost_KitSupplyDropPod", "Assets/Models/MMOFPS/Kit/supply_drop_pod.obj",
                      {238.5f, kPadY + 0.05f, 3837.5f}, 25.0f, {1.05f, 1.05f, 1.05f}, {0.94f, 0.60f, 0.26f, 1.0f},
                      0.20f);

            // 6. Faction Garrison Squad & Colossus Exo-Frame (distinct faction/class tints).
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

            m_built = true;
        }

        ::World* m_showcaseWorld{nullptr};
        std::shared_ptr<bool> m_showcaseWorldAlive;
        uint64_t m_showcaseNonce{0};
        std::vector<uint32_t> m_entities;
        uint32_t m_cameraEntity{UINT32_MAX};
        uint32_t m_holoTreeEntity{UINT32_MAX};
        bool m_ownsCamera{false};
        bool m_built{false};
    };
} // namespace Terrafront
