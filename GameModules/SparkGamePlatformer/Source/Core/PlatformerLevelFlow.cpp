/**
 * @file PlatformerLevelFlow.cpp
 * @brief Per-frame platformer level orchestration shared by the module and its tests.
 */

#include "PlatformerLevelFlow.h"
#include "Checkpoint/PlatformerCheckpointSystem.h"
#include "Collectible/PlatformerCollectibleSystem.h"
#include "Hazard/PlatformerHazardSystem.h"
#include "Level/PlatformerLevelSystem.h"
#include "Player/PlatformerPlayerController.h"

#include <Spark/ITemplateSceneService.h>
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <cmath>

namespace Platformer
{
    namespace
    {
        // Blender platformer kit (tools/blender/author_platformer_kit.py): metres, pivot at the ground-contact
        // centre, front facing +Z. floating_platform is a 3 x 1 x 3 m island whose turf top is y = 1, and
        // spring_pad is 1 m across with its launch cap at y = 0.58.
        constexpr float PlatformMeshFootprint = 3.0f;
        constexpr float PlatformMeshHeight = 1.0f;
        constexpr float SpringPadCapHeight = 0.58f;
        constexpr float GoalFlagBackInset = 0.6f; ///< Flag stands this far inside the goal platform's back edge
        constexpr float MainCameraOffsetX = 3.9f;
        constexpr float MainCameraOffsetY = 4.65f;
        constexpr float MainCameraOffsetZ = -14.8f;
        constexpr float MainCameraPitchDegrees = 11.8f;
        constexpr float MainCameraFovDegrees = 60.0f;
        constexpr float MainCameraNearPlane = 0.1f;
        constexpr float MainCameraFarPlane = 500.0f;

        Spark::ITemplateSceneService* SceneService(const PlatformerLevelSystem& level)
        {
            Spark::IEngineContext* context = level.GetContext();
            return context ? context->GetTemplateSceneService() : nullptr;
        }

        /// Kit transform for one platform collider: the mesh's walkable top sits on the collider's top surface.
        Spark::TemplateTransform PlatformKitTransform(const PlatformCollider& collider)
        {
            const float centreX = (collider.minX + collider.maxX) * 0.5f;
            const float centreZ = (collider.minZ + collider.maxZ) * 0.5f;
            const float width = collider.maxX - collider.minX;
            const float depth = collider.maxZ - collider.minZ;
            if (collider.type == PlatformType::Bouncy)
            {
                // A Bouncy platform is one big spring pad (uniformly scaled to the pad's footprint).
                const float scale = std::min(width, depth);
                return {centreX, collider.maxY - SpringPadCapHeight * scale, centreZ, 0.0f, 0.0f, 0.0f, scale, scale,
                        scale};
            }
            return {
                centreX, collider.maxY - PlatformMeshHeight, centreZ, 0.0f, 0.0f, 0.0f, width / PlatformMeshFootprint,
                1.0f,    depth / PlatformMeshFootprint};
        }

        Spark::TemplateTransform DeckTransform(const PlatformCollider& collider)
        {
            auto deck = PlatformKitTransform(collider);
            deck.scaleX = collider.maxX - collider.minX;
            deck.scaleZ = collider.maxZ - collider.minZ;
            return deck;
        }
    } // namespace

    PlatformerLevelFlow::PlatformerLevelFlow(PlatformerLevelSystem& level, PlatformerPlayerController& player,
                                             PlatformerCollectibleSystem& collectibles, PlatformerHazardSystem& hazards,
                                             PlatformerCheckpointSystem& checkpoints)
        : m_level(level), m_player(player), m_collectibles(collectibles), m_hazards(hazards), m_checkpoints(checkpoints)
    {
    }

    PlatformerLevelFlow::~PlatformerLevelFlow()
    {
        RemoveLevelKit();
    }

    bool PlatformerLevelFlow::StartLevel(uint32_t index)
    {
        if (!m_level.LoadLevel(index))
        {
            return false;
        }

        const SpawnPoint spawn = m_level.GetCurrentSpawnPoint();
        m_checkpoints.ResetLevel(index);
        m_checkpoints.SetActiveLevel(index);
        m_checkpoints.SetLevelSpawn(spawn.x, spawn.y, spawn.z);
        m_collectibles.ResetLevel(index);
        m_player.Respawn();
        PlaceLevelKit();
        return true;
    }

    void PlatformerLevelFlow::DetachPresentation()
    {
        RemoveLevelKit();
        m_collectibles.RemovePickupMeshes();
        m_hazards.RemoveHazardMeshes();
    }

    void PlatformerLevelFlow::RebuildPresentation()
    {
        m_collectibles.PlacePickupMeshes();
        m_hazards.PlaceHazardMeshes();
        PlaceLevelKit();
    }

    LevelFrameResult PlatformerLevelFlow::StepFrame(float deltaTime)
    {
        LevelFrameResult result{};
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return result;
        }
        deltaTime = std::min(deltaTime, 0.25f);

        m_level.Update(deltaTime);
        m_player.Update(deltaTime);
        m_collectibles.Update(deltaTime);
        m_hazards.Update(deltaTime);

        const PlayerPosition position = m_player.GetPlayerPosition();
        // Death has a fixed restart delay. The last position cannot collect items or complete the level.
        if (m_player.GetLives() > 0)
        {
            for (const CollectedPickup& pickup :
                 m_collectibles.CheckCollection(position.x, position.y, position.z, m_player.IsMagnetActive()))
            {
                ++result.pickups;
                switch (pickup.type)
                {
                case CollectibleType::AbilityOrb:
                    m_player.UnlockAbility(pickup.abilityType);
                    break;
                case CollectibleType::HealthPickup:
                case CollectibleType::ExtraLife:
                    m_player.GrantLives(std::max(1, pickup.value));
                    break;
                default:
                    break;
                }
            }

            m_checkpoints.CheckActivation(position.x, position.y, position.z);

            float knockbackX = 0.0f;
            float knockbackY = 0.0f;
            const int damage =
                m_hazards.CheckHazardCollision(position.x, position.y, position.z, knockbackX, knockbackY);
            if (damage > 0 && m_player.TakeDamage(damage))
            {
                result.hazardDamage = damage;
                m_player.ApplyImpulse(knockbackX, knockbackY);
            }

            result.goalReached =
                m_player.GetLives() > 0 && m_level.TryCompleteAtPosition(position.x, position.y, position.z, 0);
        }

        m_checkpoints.Update(deltaTime);

        if (m_level.GetContext() && m_level.GetContext()->IsHeadless())
        {
            // The other two systems release their own live sessions during Update above.
            if (m_sceneService)
            {
                RemoveLevelKit();
            }
            return result;
        }
        auto* scene = SceneService(m_level);
        if (scene && (scene != m_sceneService || !scene->IsSessionActive(m_sceneSession) ||
                      (m_courier.body != Spark::InvalidTemplateEntity &&
                       !scene->HasMeshRenderer(m_sceneSession, m_courier.body))))
        {
            PlaceLevelKit();
        }
        if (scene && scene == m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession)
        {
            SyncCourier(deltaTime);
            SyncCamera(position.x, position.y, position.z);
        }
        return result;
    }

    void PlatformerLevelFlow::StepFixed(float fixedDeltaTime)
    {
        if (!std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
        {
            return;
        }
        fixedDeltaTime = std::min(fixedDeltaTime, 0.25f);

        m_level.StepPlatforms(fixedDeltaTime);
        // A host may switch modes between a frame and the next physics tick.
        if (m_level.GetContext() && m_level.GetContext()->IsHeadless())
        {
            if (m_sceneService || m_hazards.m_sceneService || m_collectibles.m_sceneService)
            {
                DetachPresentation();
            }
        }
        else
        {
            SyncLevelKit();
        }
        m_player.FixedUpdate(fixedDeltaTime);

        const PlayerPosition position = m_player.GetPlayerPosition();
        float windX = 0.0f;
        float windY = 0.0f;
        m_hazards.GetWindForce(position.x, position.y, position.z, windX, windY);
        m_player.ApplyImpulse(windX * fixedDeltaTime, windY * fixedDeltaTime);
    }

    void PlatformerLevelFlow::SyncCamera(float x, float y, float z)
    {
        auto* context = m_level.GetContext();
        auto* world = context->GetWorld();
        const auto owner = reinterpret_cast<uintptr_t>(this);
        if (context->IsHeadless() || (world && Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, owner)))
        {
            if (m_cameraEntity != Spark::InvalidTemplateEntity)
            {
                m_sceneService->DestroyOwnedEntity(m_sceneSession, m_cameraEntity);
                m_cameraEntity = Spark::InvalidTemplateEntity;
            }
            return;
        }
        const Spark::TemplateTransform view{
            x + MainCameraOffsetX, y + MainCameraOffsetY, z + MainCameraOffsetZ, MainCameraPitchDegrees, 0, 0, 1, 1, 1};
        // HasCamera checks component presence only. With a foreign main already ruled out,
        // ignoring nonce zero finds our nonzero owner only while its camera remains main.
        if (m_sceneService->HasCamera(m_sceneSession, m_cameraEntity) &&
            (!world || Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, 0)) &&
            m_sceneService->SetTransform(m_sceneSession, m_cameraEntity, view))
        {
            return;
        }
        m_sceneService->DestroyOwnedEntity(m_sceneSession, m_cameraEntity);
        m_cameraEntity =
            m_sceneService->CreateMainCamera(m_sceneSession, "Platformer_MainCamera", view, MainCameraFovDegrees,
                                             MainCameraNearPlane, MainCameraFarPlane);
        if (world && m_cameraEntity != Spark::InvalidTemplateEntity)
        {
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, m_cameraEntity, owner, {});
        }
    }

    void PlatformerLevelFlow::PlaceLevelKit()
    {
        RemoveLevelKit();
        Spark::ITemplateSceneService* service = SceneService(m_level);
        if (!service || !m_level.GetContext() || m_level.GetContext()->IsHeadless())
        {
            return; // No scene service (headless tests): the level plays without meshes.
        }

        const Spark::TemplateSceneSessionId session = service->OpenLiveWorldSession("SparkGamePlatformer.Level");
        if (session == Spark::InvalidTemplateSceneSession)
        {
            return;
        }

        m_sceneService = service;
        m_sceneSession = session;

        const SpawnPoint spawn = m_level.GetCurrentSpawnPoint();
        const PlayerPosition feet = m_player.GetPlayerPosition();
        SyncCamera(feet.x, feet.y, feet.z);

        const std::vector<PlatformCollider>& colliders = m_level.GetActiveColliders();
        m_kitEntities.reserve(2 * colliders.size() + 25 + m_checkpoints.GetCheckpoints().size());
        for (const PlatformCollider& collider : colliders)
        {
            const bool springPad = collider.type == PlatformType::Bouncy;
            const Spark::TemplateEntityId entity =
                service->CreateMeshProp(session, springPad ? "Platformer_SpringPad" : "Platformer_Platform",
                                        springPad ? "Assets/Models/Platformer/Kit/spring_pad.obj"
                                                  : "Assets/Models/Platformer/Kit/floating_platform.obj",
                                        PlatformKitTransform(collider));
            m_kitEntities.push_back(entity);
            if (entity != Spark::InvalidTemplateEntity)
            {
                service->SetEntityColorTint(session, entity,
                                            springPad ? Spark::TemplateColorRgba{1, 0.62f, 0.34f, 1}
                                                      : Spark::TemplateColorRgba{0.48f, 0.49f, 0.69f, 1});
                service->SetEntityVisible(session, entity, collider.solid);
            }
        }
        for (const PlatformCollider& collider : colliders)
        {
            // Parallel slots preserve indexing even for springs or a failed mesh creation.
            const auto deck =
                collider.type == PlatformType::Bouncy
                    ? Spark::InvalidTemplateEntity
                    : service->CreateMeshProp(session, "Platformer_Deck", "Assets/Models/Platformer/Quay/quay_deck.obj",
                                              DeckTransform(collider));
            m_kitEntities.push_back(deck);
            if (deck != Spark::InvalidTemplateEntity)
            {
                service->SetEntityVisible(session, deck, collider.solid);
            }
        }

        // Main-thread presentation owned by this scene session. Keep scenery after collider meshes because
        // SyncLevelKit addresses the first colliders.size() entries directly. These props have no gameplay collision.
        const auto landmark = [&](const char* name, const char* path, const Spark::TemplateTransform& pose,
                                  const Spark::TemplateColorRgba& tint, float emissive)
        {
            const auto entity = service->CreateMeshProp(session, name, path, pose);
            m_kitEntities.push_back(entity);
            if (entity != Spark::InvalidTemplateEntity)
            {
                service->SetEntityColorTint(session, entity, tint);
                service->SetEntityEmissive(session, entity, emissive);
            }
            return entity;
        };
        // Keep non-playable landmarks behind the route and out of the foreground silhouette.
        landmark("Platformer_BellTower", "Assets/Models/Platformer/Kit/platformer_crystal_bell_tower.obj",
                 {spawn.x - 8, spawn.y - 5.75f, spawn.z + 14, 0, 154, 0, 1.24f, 1.24f, 1.24f}, {0.72f, 0.66f, 0.76f, 1},
                 0);
        landmark("Platformer_GearBridge", "Assets/Models/Platformer/Kit/platformer_clockwork_gear_bridge.obj",
                 {spawn.x - 15, spawn.y - 5.75f, spawn.z + 14, 0, 180, 0, 1, 1, 1}, {0.62f, 0.45f, 0.51f, 1}, 0);
        landmark("Platformer_WindmillLift", "Assets/Models/Platformer/Kit/platformer_windmill_lift.obj",
                 {spawn.x + 31, spawn.y - 8, spawn.z + 18, 0, 168, 0, 1.66f, 1.66f, 1.66f}, {0.51f, 0.69f, 0.74f, 1},
                 0);
        for (int island = 0; island < 5; ++island)
        {
            const float step = static_cast<float>(island);
            const float x = spawn.x + 40 + step * 10;
            const float y = spawn.y + 5 + step * 1.2f;
            const float z = spawn.z + 44 + static_cast<float>(island % 2) * 4.5f;
            landmark("Platformer_SkyIsland", "Assets/Models/Platformer/Kit/floating_platform.obj",
                     {x, y, z, 0, step * 12.0f, 0, 1.05f, 1.8f, 1.05f}, {0.48f, 0.49f, 0.69f, 1}, 0);
            landmark("Platformer_SkyGem", "Assets/Models/Platformer/Kit/gem.obj",
                     {x, y + (island == 2 ? 4.1f : 2.3f), z, 0, step * 30.0f, 0, 1.8f, 1.8f, 1.8f},
                     {0.24f, 0.42f, 0.68f, 1}, 0);
            if (island == 2)
            {
                landmark("Platformer_SpringLauncher", "Assets/Models/Platformer/Kit/platformer_spring_launcher_pad.obj",
                         {x, y + 1.8f, z, 0, 196, 0, 1, 1, 1}, {0.77f, 0.52f, 0.53f, 1}, 0);
            }
            else if (island == 1 || island == 3)
            {
                landmark("Platformer_SkySpring", "Assets/Models/Platformer/Kit/spring_pad.obj",
                         {x + 0.7f, y + 1.8f, z, 0, 0, 0, 1.2f, 1.2f, 1.2f}, {1, 0.62f, 0.34f, 1}, 0);
            }
        }
        for (const CheckpointData& checkpoint : m_checkpoints.GetCheckpoints())
        {
            if (checkpoint.levelIndex == m_level.GetCurrentLevelIndex())
            {
                m_kitEntities.push_back(service->CreateMeshProp(
                    session, "Platformer_CheckpointBeacon", "Assets/Models/Platformer/Kit/checkpoint_beacon.obj",
                    {checkpoint.posX, checkpoint.posY, checkpoint.posZ + 1.0f, 0, 0, 0, 1, 1, 1}));
            }
        }

        // Every level's last platform is its goal platform, centred on the goal point
        // (PlatformerLevelSystem::Build*Level); the flag stands near its back edge, turned to face the camera
        // (which follows from -Z) with the pennant flying on toward +X.
        if (!colliders.empty())
        {
            const PlatformCollider& goal = colliders.back();
            const float centre = (goal.minX + goal.maxX) * 0.5f;
            const float archScale = (std::min)(1.0f, (goal.maxX - goal.minX) / 4.5f);
            const Spark::TemplateTransform goalTransform{centre - 1.23f * archScale,
                                                         goal.maxY,
                                                         goal.maxZ - GoalFlagBackInset,
                                                         0.0f,
                                                         180.0f,
                                                         0.0f,
                                                         1.0f,
                                                         1.0f,
                                                         1.0f};
            const Spark::TemplateEntityId entity = service->CreateMeshProp(
                session, "Platformer_GoalFlag", "Assets/Models/Platformer/Kit/goal_flag.obj", goalTransform);
            m_kitEntities.push_back(entity);
            m_kitEntities.push_back(service->CreateMeshProp(
                session, "Platformer_GoalArch", "Assets/Models/Platformer/Kit/goal_arch.obj",
                {centre, goal.maxY, goal.maxZ - GoalFlagBackInset - 0.93f, 0, 180, 0, archScale, 1, archScale}));
        }

        const auto part = [&](const char* name, const char* path)
        { return landmark(name, path, {feet.x, feet.y, feet.z, 0, 0, 0, 1, 1, 1}, {1, 1, 1, 1}, 0); };
        m_courier.body = part("Platformer_Courier", "Assets/Models/Platformer/Quay/rill.obj");
        m_courier.nearBoot = part("Platformer_NearBoot", "Assets/Models/Platformer/Quay/boot.obj");
        m_courier.farBoot = part("Platformer_FarBoot", "Assets/Models/Platformer/Quay/boot.obj");
        m_courier.marker = part("Platformer_Landing", "Assets/Models/Platformer/Quay/plumb.obj");
        m_courier.sky = part("Platformer_Sky", "Assets/Models/Platformer/Quay/trade_sky.obj");
        m_courier.coast = part("Platformer_Coast", "Assets/Models/Platformer/Quay/quayside.obj");
        m_courier.airship = part("Platformer_Airship", "Assets/Models/Platformer/Quay/postship.obj");
        SyncCourier(0.0f);
    }

    void PlatformerLevelFlow::SyncCourier(float deltaTime)
    {
        // All ids belong to this level session. A missing prop never prevents the other poses updating.
        const PlayerPosition feet = m_player.GetPlayerPosition();
        const float x = feet.x;
        const float y = feet.y;
        const float z = feet.z;
        const auto pose = [&](Spark::TemplateEntityId id, const Spark::TemplateTransform& transform)
        {
            if (id != Spark::InvalidTemplateEntity)
            {
                m_sceneService->SetTransform(m_sceneSession, id, transform);
            }
        };

        const bool alive = m_player.GetLives() > 0;
        const float direction = m_player.GetFacingDirection() < 0.0f ? -1.0f : 1.0f;
        const float yaw = direction < 0 ? 180.0f : 0.0f;
        // Advance by distance, not frame count. Each boot rotates about its hip in model space.
        const float speed = std::abs(m_player.GetPlayerVelocity().x);
        const bool walking = alive && m_player.IsGrounded() && speed > 0.05f;
        if (walking)
        {
            m_courier.stride = std::fmod(m_courier.stride + deltaTime * speed * 2.6f, 6.2831853f);
        }
        else
        {
            m_courier.stride = 0.0f;
        }
        const float swing = m_player.IsGrounded() ? 25.0f * std::sin(m_courier.stride) : 33.0f;
        constexpr float DeckLip = 0.018f;
        const float hip = y + DeckLip + 0.44f;
        pose(m_courier.body, {x, y + DeckLip, z, 0, yaw, 0, 1, 1, 1});
        pose(m_courier.nearBoot, {x - 0.105f * direction, hip, z - 0.136f, 0, yaw, -swing, 1, 1, 1});
        pose(m_courier.farBoot, {x + 0.105f * direction, hip, z + 0.136f, 0, yaw, swing, 1, 1, 1});
        if (alive != m_courier.visible)
        {
            for (const auto id : {m_courier.body, m_courier.nearBoot, m_courier.farBoot})
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_sceneService->SetEntityVisible(m_sceneSession, id, alive);
                }
            }
            m_courier.visible = alive;
        }

        // A contact target belongs only on the highest solid surface directly under the feet.
        // Never paint it on the scenery, a collapsed platform or the floor of a gap.
        const PlatformCollider* below = nullptr;
        for (const auto& c : m_level.GetActiveColliders())
        {
            if (c.solid && c.maxY <= y + 0.001f && PlatformerPlayerController::OverlapsFootprint(c, x, z) &&
                (!below || c.maxY > below->maxY))
            {
                below = &c;
            }
        }
        if (m_courier.marker != Spark::InvalidTemplateEntity)
        {
            m_sceneService->SetEntityVisible(m_sceneSession, m_courier.marker, alive && below);
            if (alive && below)
            {
                const float size = std::clamp(1.0f - (y - below->maxY) * 0.05f, 0.54f, 1.0f);
                // plumb.obj has a 0.49 m radius. Keep the whole projected disc inside the deck
                // when the feet still have support but their centre already overhangs an edge.
                constexpr float Radius = 0.49f;
                const float sx = std::min(size * 1.3f, (below->maxX - below->minX) / (2.0f * Radius));
                const float sz = std::min(size * 1.04f, (below->maxZ - below->minZ) / (2.0f * Radius));
                const auto inset = [](float value, float low, float high, float radius)
                {
                    return low + radius < high - radius ? std::clamp(value, low + radius, high - radius)
                                                        : (low + high) * 0.5f;
                };
                const float cx = inset(x, below->minX, below->maxX, Radius * sx);
                const float cz = inset(z, below->minZ, below->maxZ, Radius * sz);
                pose(m_courier.marker, {cx, below->maxY + 0.021f, cz, 0, 0, 0, sx, 1, sz});
            }
        }

        // Three independently moving depth planes. The far sky tracks vertical climbs to keep the horizon in view.
        pose(m_courier.sky, {x * 0.86f, y * 0.84f, z + 66, 0, 0, 0, 1, 1, 1});
        pose(m_courier.coast, {x * 0.61f, y * 0.58f, z + 25, 0, 0, 0, 1, 1, 1});
        pose(m_courier.airship, {x * 0.82f + 7, y * 0.7f + 7.6f, z + 9, 0, 0, 0, 1.1f, 1.1f, 1.1f});
    }

    void PlatformerLevelFlow::SyncLevelKit()
    {
        if (m_kitEntities.empty() || !m_sceneService || m_sceneSession == Spark::InvalidTemplateSceneSession ||
            SceneService(m_level) != m_sceneService)
        {
            return;
        }

        // Moving, falling and disappearing platforms change their colliders every step; the meshes follow them.
        const std::vector<PlatformCollider>& colliders = m_level.GetActiveColliders();
        if (m_kitEntities.size() < 2 * colliders.size())
        {
            return;
        }
        for (size_t index = 0; index < colliders.size(); ++index)
        {
            const auto& collider = colliders[index];
            if (collider.type == PlatformType::Static || collider.type == PlatformType::Bouncy)
            {
                continue;
            }
            const auto sync = [&](Spark::TemplateEntityId id, const Spark::TemplateTransform& transform)
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_sceneService->SetTransform(m_sceneSession, id, transform);
                    m_sceneService->SetEntityVisible(m_sceneSession, id, collider.solid);
                }
            };
            sync(m_kitEntities[index], PlatformKitTransform(collider));
            sync(m_kitEntities[index + colliders.size()], DeckTransform(collider));
        }
    }

    void PlatformerLevelFlow::RemoveLevelKit()
    {
        // Only touch the scene service session that created these entities while it is still active.
        if (m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession &&
            SceneService(m_level) == m_sceneService)
        {
            for (const Spark::TemplateEntityId entity : m_kitEntities)
            {
                if (entity != Spark::InvalidTemplateEntity)
                {
                    m_sceneService->DestroyOwnedEntity(m_sceneSession, entity);
                }
            }
            if (m_cameraEntity != Spark::InvalidTemplateEntity)
            {
                m_sceneService->DestroyOwnedEntity(m_sceneSession, m_cameraEntity);
            }
            m_sceneService->CloseSession(m_sceneSession);
        }
        m_kitEntities.clear();
        m_courier = {};
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_sceneSession = Spark::InvalidTemplateSceneSession;
        m_sceneService = nullptr;
    }

    std::size_t PlatformerLevelFlow::GetLiveKitPropCount() const
    {
        if (!m_sceneService || SceneService(m_level) != m_sceneService ||
            !m_sceneService->IsSessionActive(m_sceneSession))
        {
            return 0;
        }
        std::size_t count = 0;
        for (const auto entity : m_kitEntities)
        {
            if (m_sceneService->HasMeshRenderer(m_sceneSession, entity))
            {
                ++count;
            }
        }
        return count;
    }
} // namespace Platformer
