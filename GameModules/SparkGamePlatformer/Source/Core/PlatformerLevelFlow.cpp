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
        constexpr float MainCameraOffsetX = 8.0f;
        constexpr float MainCameraOffsetY = 7.5f;
        constexpr float MainCameraOffsetZ = -23.0f;
        constexpr float MainCameraPitchDegrees = 15.0f;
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

        PlaceLevelKit();

        const SpawnPoint spawn = m_level.GetCurrentSpawnPoint();
        m_checkpoints.ResetLevel(index);
        m_checkpoints.SetActiveLevel(index);
        m_checkpoints.SetLevelSpawn(spawn.x, spawn.y, spawn.z);
        m_collectibles.ResetLevel(index);
        m_player.Respawn();
        return true;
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
        const int damage = m_hazards.CheckHazardCollision(position.x, position.y, position.z, knockbackX, knockbackY);
        if (damage > 0 && m_player.TakeDamage(damage))
        {
            result.hazardDamage = damage;
            m_player.ApplyImpulse(knockbackX, knockbackY);
        }

        result.goalReached = m_level.TryCompleteAtPosition(position.x, position.y, position.z, 0);

        m_checkpoints.Update(deltaTime);

        auto* scene = SceneService(m_level);
        if (scene && !m_level.GetContext()->IsHeadless() &&
            (scene != m_sceneService || !scene->IsSessionActive(m_sceneSession)))
        {
            PlaceLevelKit();
        }
        if (scene && scene == m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession)
        {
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
        SyncLevelKit();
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
        if (m_sceneService->HasCamera(m_sceneSession, m_cameraEntity) &&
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

        // Stage the main camera framing the active level's start and initial platforms.
        const SpawnPoint spawn = m_level.GetCurrentSpawnPoint();
        SyncCamera(spawn.x, spawn.y, spawn.z);

        const std::vector<PlatformCollider>& colliders = m_level.GetActiveColliders();
        m_kitEntities.reserve(colliders.size() + 18 + m_checkpoints.GetCheckpoints().size());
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
                                            springPad ? Spark::TemplateColorRgba{1, 0.63f, 0.38f, 1}
                                                      : Spark::TemplateColorRgba{0.77f, 1, 0.66f, 1});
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
        };
        // A second, elevated route in the backdrop joins the bell tower to the first sky island.
        landmark("Platformer_BellTower", "Assets/Models/Platformer/Kit/platformer_crystal_bell_tower.obj",
                 {spawn.x - 7.45f, spawn.y + 1, spawn.z + 8, 0, 154, 0, 1.28f, 1.28f, 1.28f}, {0.55f, 0.82f, 1, 1},
                 0.18f);
        landmark("Platformer_GearBridge", "Assets/Models/Platformer/Kit/platformer_clockwork_gear_bridge.obj",
                 {spawn.x - 1.85f, spawn.y + 1.55f, spawn.z + 8, 0, 180, 0, 1, 1, 1}, {1, 0.71f, 0.35f, 1}, 0.04f);
        landmark("Platformer_WindmillLift", "Assets/Models/Platformer/Kit/platformer_windmill_lift.obj",
                 {spawn.x + 5, spawn.y, spawn.z + 13, 0, 168, 0, 1, 1, 1}, {1, 1, 1, 1}, 0.0f);
        for (int island = 0; island < 5; ++island)
        {
            const float step = static_cast<float>(island);
            const float x = spawn.x + 4.0f + step * 5.3f;
            const float y = spawn.y + 2.0f + step * 1.6f;
            const float z = spawn.z + 8.0f + static_cast<float>(island % 2) * 3.5f;
            m_kitEntities.push_back(service->CreateMeshProp(session, "Platformer_SkyIsland",
                                                            "Assets/Models/Platformer/Kit/floating_platform.obj",
                                                            {x, y, z, 0, step * 12.0f, 0, 1.05f, 1.8f, 1.05f}));
            m_kitEntities.push_back(
                service->CreateMeshProp(session, "Platformer_SkyGem", "Assets/Models/Platformer/Kit/gem.obj",
                                        {x, y + (island == 2 ? 4.1f : 2.3f), z, 0, step * 30.0f, 0, 1.8f, 1.8f, 1.8f}));
            if (m_kitEntities.back() != Spark::InvalidTemplateEntity)
            {
                service->SetEntityColorTint(session, m_kitEntities.back(), {0.44f, 0.94f, 1, 1});
            }
            if (island == 2)
            {
                landmark("Platformer_SpringLauncher", "Assets/Models/Platformer/Kit/platformer_spring_launcher_pad.obj",
                         {x, y + 1.8f, z, 0, 196, 0, 1, 1, 1}, {1, 0.43f, 0.29f, 1}, 0.12f);
            }
            else if (island == 1 || island == 3)
            {
                m_kitEntities.push_back(service->CreateMeshProp(session, "Platformer_SkySpring",
                                                                "Assets/Models/Platformer/Kit/spring_pad.obj",
                                                                {x + 0.7f, y + 1.8f, z, 0, 0, 0, 1.2f, 1.2f, 1.2f}));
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
        const size_t count = std::min(colliders.size(), m_kitEntities.size());
        for (size_t index = 0; index < count; ++index)
        {
            const Spark::TemplateEntityId entity = m_kitEntities[index];
            if (entity == Spark::InvalidTemplateEntity)
            {
                continue;
            }
            Spark::TemplateTransform transform{};
            if (!m_sceneService->GetTransform(m_sceneSession, entity, transform))
            {
                continue;
            }
            const Spark::TemplateTransform desired = PlatformKitTransform(colliders[index]);
            transform.posX = desired.posX;
            transform.posY = desired.posY;
            transform.posZ = desired.posZ;
            m_sceneService->SetTransform(m_sceneSession, entity, transform);
            m_sceneService->SetEntityVisible(m_sceneSession, entity, colliders[index].solid);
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
