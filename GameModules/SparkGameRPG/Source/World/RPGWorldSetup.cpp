/**
 * @file RPGWorldSetup.cpp
 * @brief RPG world areas, encounter tables, and streaming registration
 */

#include "RPGWorldSetup.h"
#include "RPGLandmarks.h"
#include "Oakhollow.h"
#include "Gameplay/RPGDemoSession.h"
#include "NPC/RPGNPCSystem.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeTypes.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/ModuleLog.h>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace RPG
{

    bool RPGWorldSetup::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;
        m_worldTime = 0.0f;

        DefineWorldAreas();
        RegisterAreasWithStreaming();
        ConfigureOriginRebasing();

        m_initialized = true;
        return true;
    }

    void RPGWorldSetup::DefineWorldAreas()
    {
        m_areas.clear();

        // Area 1: Oakhollow Village — safe hub, merchants, quest givers
        RPGAreaInfo village{};
        village.areaId = 1;
        village.name = "Village";
        village.description = "Oakhollow, a peaceful hamlet nestled at the forest's edge";
        village.boundsMinX = -200.0f;
        village.boundsMinY = -10.0f;
        village.boundsMinZ = -200.0f;
        village.boundsMaxX = 200.0f;
        village.boundsMaxY = 100.0f;
        village.boundsMaxZ = 200.0f;
        village.suggestedLevel = 1;
        village.isSafeZone = true;
        village.connectedAreas = {2, 5}; // Forest, Swamp
        village.propMeshPaths = {"Assets/Models/RPG/Kit/village_well.obj", "Assets/Models/RPG/Kit/quest_signpost.obj",
                                 "Assets/Models/RPG/Kit/barrel.obj", "Assets/Models/RPG/Kit/village_cottage.obj",
                                 "Assets/Models/RPG/Kit/hearth_brazier.obj"};
        // No encounters in safe zone
        m_areas.push_back(village);

        // Area 2: Thornwood Forest — open-world exploration, wildlife and wolves
        RPGAreaInfo forest{};
        forest.areaId = 2;
        forest.name = "Forest";
        forest.description = "Thornwood Forest, dense and teeming with wildlife and lurking dangers";
        forest.boundsMinX = 200.0f;
        forest.boundsMinY = -50.0f;
        forest.boundsMinZ = -1000.0f;
        forest.boundsMaxX = 2000.0f;
        forest.boundsMaxY = 300.0f;
        forest.boundsMaxZ = 1000.0f;
        forest.suggestedLevel = 2;
        forest.isSafeZone = false;
        forest.connectedAreas = {1, 3, 4}; // Village, Dungeon, Castle
        forest.propMeshPaths = {"Assets/Models/RPG/Kit/quest_signpost.obj"};
        forest.encounters = {
            {100, "Shadow Wolf", 1, 3, 10.0f}, {101, "Forest Spider", 2, 4, 7.0f},    {102, "Goblin Scout", 2, 5, 5.0f},
            {103, "Wild Boar", 1, 2, 8.0f},    {104, "Thornwood Treant", 4, 6, 2.0f},
        };
        m_areas.push_back(forest);

        // Area 3: Shadow Crypt — underground dungeon
        RPGAreaInfo dungeon{};
        dungeon.areaId = 3;
        dungeon.name = "Dungeon";
        dungeon.description = "The Shadow Crypt, an ancient burial site corrupted by dark magic";
        dungeon.boundsMinX = -150.0f;
        dungeon.boundsMinY = -200.0f;
        dungeon.boundsMinZ = -150.0f;
        dungeon.boundsMaxX = 150.0f;
        dungeon.boundsMaxY = 0.0f;
        dungeon.boundsMaxZ = 150.0f;
        dungeon.suggestedLevel = 5;
        dungeon.isSafeZone = false;
        dungeon.connectedAreas = {2}; // Forest
        dungeon.propMeshPaths = {"Assets/Models/RPG/Kit/wall_sconce.obj",    "Assets/Models/RPG/Kit/treasure_chest.obj",
                                 "Assets/Models/RPG/Kit/barrel.obj",         "Assets/Models/RPG/Kit/dungeon_arch.obj",
                                 "Assets/Models/RPG/Kit/hearth_brazier.obj", "Assets/Models/RPG/Kit/oath_altar.obj"};
        dungeon.encounters = {
            {200, "Skeleton Warrior", 4, 6, 8.0f},   {201, "Phantom", 5, 7, 5.0f},
            {202, "Crypt Crawler", 4, 5, 7.0f},      {203, "Bone Golem", 6, 8, 3.0f},
            {204, "Shadow Necromancer", 5, 7, 4.0f},
        };
        m_areas.push_back(dungeon);

        // Area 4: Thornwall Castle — endgame zone, undead siege
        RPGAreaInfo castle{};
        castle.areaId = 4;
        castle.name = "Castle";
        castle.description = "Thornwall Castle, once a bastion of the realm, now overrun by the undead";
        castle.boundsMinX = -300.0f;
        castle.boundsMinY = 0.0f;
        castle.boundsMinZ = 1000.0f;
        castle.boundsMaxX = 300.0f;
        castle.boundsMaxY = 200.0f;
        castle.boundsMaxZ = 1600.0f;
        castle.suggestedLevel = 8;
        castle.isSafeZone = false;
        castle.connectedAreas = {2}; // Forest
        castle.propMeshPaths = {"Assets/Models/RPG/Kit/wall_sconce.obj",    "Assets/Models/RPG/Kit/treasure_chest.obj",
                                "Assets/Models/RPG/Kit/barrel.obj",         "Assets/Models/RPG/Kit/dungeon_arch.obj",
                                "Assets/Models/RPG/Kit/hearth_brazier.obj", "Assets/Models/RPG/Kit/oath_altar.obj"};
        castle.encounters = {
            {300, "Undead Soldier", 7, 10, 8.0f},
            {301, "Wraith Knight", 8, 11, 5.0f},
            {302, "Siege Abomination", 9, 12, 3.0f},
            {303, "Dark Archer", 7, 9, 6.0f},
        };
        m_areas.push_back(castle);

        // Area 5: Mirefen Swamp — poisonous wetlands
        RPGAreaInfo swamp{};
        swamp.areaId = 5;
        swamp.name = "Swamp";
        swamp.description = "Mirefen Swamp, a fetid marshland thick with fog and venomous creatures";
        swamp.boundsMinX = -500.0f;
        swamp.boundsMinY = -30.0f;
        swamp.boundsMinZ = -800.0f;
        swamp.boundsMaxX = -200.0f;
        swamp.boundsMaxY = 50.0f;
        swamp.boundsMaxZ = 200.0f;
        swamp.suggestedLevel = 4;
        swamp.isSafeZone = false;
        swamp.connectedAreas = {1}; // Village
        swamp.propMeshPaths = {"Assets/Models/RPG/Kit/quest_signpost.obj"};
        swamp.encounters = {
            {400, "Swamp Leech", 3, 5, 9.0f},
            {401, "Bog Troll", 5, 7, 4.0f},
            {402, "Venomous Serpent", 3, 6, 7.0f},
            {403, "Marsh Wisp", 4, 6, 5.0f},
        };
        m_areas.push_back(swamp);

        Spark::ModuleLog::Info(m_context, "RPG world defined {} areas", m_areas.size());
        Spark::ModuleLog::Info(m_context, "{}",
                               "[RPG World] Defined " + std::to_string(m_areas.size()) + " world areas");
    }

    void RPGWorldSetup::RegisterAreasWithStreaming()
    {
        for (const auto& area : m_areas)
        {
            const float boundsMin[3] = {area.boundsMinX, area.boundsMinY, area.boundsMinZ};
            const float boundsMax[3] = {area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ};
            std::vector<const char*> meshPaths;
            meshPaths.reserve(area.propMeshPaths.size());
            for (const std::string& path : area.propMeshPaths)
            {
                meshPaths.push_back(path.c_str());
            }
            Spark::NativeDiagnostics::StreamingRegisterArea(m_context, area.areaId, area.name, boundsMin, boundsMax,
                                                            area.isSafeZone ? 2 : 1, meshPaths.data(), meshPaths.size(),
                                                            nullptr, 0, nullptr, 0);
        }

        Spark::ModuleLog::Info(m_context, "RPG areas registered with SeamlessAreaManager");
        Spark::ModuleLog::Info(m_context, "[RPG World] Registered areas with SeamlessAreaManager");
    }

    void RPGWorldSetup::ConfigureOriginRebasing()
    {
        if (auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr)
        {
            scenes->SetOriginRebasing(true, 3000.0f);
            Spark::ModuleLog::Info(m_context, "RPG origin rebasing enabled (threshold: 3000m)");
            Spark::ModuleLog::Info(m_context, "[RPG World] Origin rebasing enabled (threshold: 3000m)");
        }
    }

    void RPGWorldSetup::Update(float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        deltaTime = (std::min)(deltaTime, 0.25f);
        m_worldTime += deltaTime;

        // The engine lifecycle owns the host service tick. Standalone tests that
        // use the per-image fallback own that fallback's tick locally.
        Spark::NativeDiagnostics::StreamingTickFallback(m_context, deltaTime);
    }

    void RPGWorldSetup::Shutdown()
    {
        if (!m_initialized)
        {
            ClearShowcaseScene();
            return;
        }

        ClearShowcaseScene();

        for (const auto& area : m_areas)
        {
            Spark::NativeDiagnostics::StreamingUnregisterArea(m_context, area.areaId);
        }

        m_areas.clear();
        m_context = nullptr;
        m_initialized = false;
    }

    namespace
    {
        DirectX::XMFLOAT4 AreaGroundTint(uint32_t areaId)
        {
            switch (areaId)
            {
            case 1: // Village — emerald meadow
                return {0.22f, 0.42f, 0.20f, 1.0f};
            case 2: // Forest — deep forest floor
                return {0.16f, 0.33f, 0.17f, 1.0f};
            case 3: // Dungeon — slate crypt stone
                return {0.20f, 0.21f, 0.26f, 1.0f};
            case 4: // Castle — weathered castle courtyard
                return {0.32f, 0.31f, 0.34f, 1.0f};
            case 5: // Swamp — bog mire
                return {0.19f, 0.28f, 0.19f, 1.0f};
            default:
                return {0.22f, 0.42f, 0.20f, 1.0f};
            }
        }
    } // namespace

    void RPGWorldSetup::BuildShowcaseScene()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world)
        {
            return;
        }

        ClearShowcaseScene();
        m_showcaseWorld = world;
        m_showcaseWorldAlive = std::make_shared<bool>(true);
        // The shared flag is unique even across overlapping DLL generations.
        m_showcaseNonce = reinterpret_cast<uintptr_t>(m_showcaseWorldAlive.get());
        const auto lifetime = Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_showcaseWorldAlive);

        m_showcaseLifetime = lifetime;
        uint32_t visibleIn = 0;
        auto spawnMesh = [&](const char* name, const char* meshPath, const DirectX::XMFLOAT3& pos,
                             const DirectX::XMFLOAT3& rot, const DirectX::XMFLOAT3& scale,
                             const DirectX::XMFLOAT4& tint, float emissive = 0.0f, bool visible = true,
                             const char* material = "", bool shadows = true) -> uint32_t
        {
            const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, name);
            const float position[3] = {pos.x, pos.y, pos.z};
            const float rotation[3] = {rot.x, rot.y, rot.z};
            const float scaling[3] = {scale.x, scale.y, scale.z};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position, rotation, scaling);
            const float color[4] = {tint.x, tint.y, tint.z, tint.w};
            Spark::NativeDiagnostics::WorldSetMeshProperties(*world, entity, meshPath, material, color, emissive,
                                                             visible, shadows);
            if (visibleIn != 0)
            {
                m_areaProps.push_back({entity, visibleIn});
            }
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, m_showcaseNonce, lifetime);
            m_showcaseEntities.push_back(entity);
            return entity;
        };

        // Preserve both pivots and the original 5 mm raised contact plane beneath the actors.
        m_showcaseGroundEntity =
            spawnMesh("RPG_Ground", "Assets/Models/RPG/Oakhollow/meadow.obj", {}, {}, {1, 1, 1}, AreaGroundTint(1),
                      0.07f, true, "Assets/Materials/RPG/Oakhollow/meadow.json");
        m_showcasePlazaEntity =
            spawnMesh("RPG_CobblestonePlaza", "Assets/Models/RPG/Oakhollow/square.obj", {1.5f, -0.045f, 2.7f}, {},
                      {1, 1, 1}, {0.83f, 0.8f, 0.74f, 1}, 0.06f, true, "Assets/Materials/RPG/Oakhollow/square.json");

        // Area-specific scenery is allocated once. Travel changes visibility, preserving entity IDs.
        for (const auto& place : Oakhollow::Places)
        {
            visibleIn = place.areas;
            spawnMesh(place.name, place.mesh, {}, {}, {1, 1, 1}, {1, 1, 1, 1}, place.emissive, false, place.material,
                      place.shadows);
        }
        visibleIn = Oakhollow::Village;
        // Authored Blender OBJ landmarks arranged around {1.5f, 0.0f, 2.5f}.
        spawnMesh("RPG_VillageWell", "Assets/Models/RPG/Kit/village_well.obj", {2.4f, 0.0f, 2.85f},
                  {0.0f, -152.0f, 0.0f}, {1.32f, 1.32f, 1.32f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_QuestSignpost", "Assets/Models/RPG/Kit/quest_signpost.obj", {-1.3f, 0.0f, 0.8f},
                  {0.0f, -161.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_A", "Assets/Models/RPG/Kit/barrel.obj", {4.4f, 0.0f, 1.8f}, {0.0f, 14.0f, 0.0f},
                  {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_B", "Assets/Models/RPG/Kit/barrel.obj", {5.15f, 0.0f, 2.35f}, {0.0f, -32.0f, 0.0f},
                  {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_C", "Assets/Models/RPG/Kit/barrel.obj", {4.75f, 0.895f, 2.1f}, {0.0f, 41.0f, 0.0f},
                  {0.95f, 0.95f, 0.95f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_TreasureChest", "Assets/Models/RPG/Kit/treasure_chest.obj", {3.5f, 0.0f, 4.7f},
                  {0.0f, -145.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});

        // Keep the road open between the well and the west hearth. The receding
        // gateway frames the altar, with cottages stepped up on the far bank.
        constexpr auto cottage = "Assets/Models/RPG/Kit/village_cottage.obj";
        spawnMesh("RPG_Cooper", cottage, {-4.3f, 0, 5.5f}, {0, 143, 0}, {1.35f, 1.35f, 1.35f},
                  {0.94f, 0.81f, 0.68f, 1});
        spawnMesh("RPG_Inn", cottage, {7.2f, 0, 7.9f}, {0, -128, 0}, {1.65f, 1.65f, 1.65f}, {1, 0.92f, 0.75f, 1});
        spawnMesh("RPG_HillHouse", cottage, {-3.5f, 0, 12}, {0, 164, 0}, {1.8f, 1.8f, 1.8f}, {0.71f, 0.78f, 0.88f, 1});
        spawnMesh("RPG_DungeonArch", "Assets/Models/RPG/Kit/dungeon_arch.obj", {1.35f, 0, 7.3f}, {0, 180, 0},
                  {1.7f, 1.7f, 1.7f}, {0.83f, 0.87f, 1, 1});
        spawnMesh("RPG_OathAltar", "Assets/Models/RPG/Kit/oath_altar.obj", {2.4f, 0, 10.4f}, {0, -164, 0},
                  {1.25f, 1.25f, 1.25f}, {1, 0.8f, 0.55f, 1}, 0.16f);
        for (const int side : {-1, 1})
        {
            const float x = 1.35f + 2.006f * side;
            spawnMesh(side < 0 ? "RPG_WallSconce_Left" : "RPG_WallSconce_Right",
                      "Assets/Models/RPG/Kit/wall_sconce.obj", {x, 2.15f, 6.56f}, {0, 180, 0}, {1.55f, 1.55f, 1.55f},
                      {1, 0.76f, 0.42f, 1}, 0.5f);
            spawnMesh(side < 0 ? "RPG_HearthWest" : "RPG_HearthEast", "Assets/Models/RPG/Kit/hearth_brazier.obj",
                      {1.05f + side * 3.35f, 0, -1.85f}, {0, 12.0f * side, 0}, {1.16f, 1.16f, 1.16f},
                      {1, 0.68f, 0.37f, 1}, 0.36f);
        }

        // Warm forge, cool copper colonnade and blue stone skyline form three depth layers.
        for (const auto& prop : RPGLandmarks::Showcase)
        {
            if (RPGLandmarks::IsValid(prop))
            {
                spawnMesh(prop.name, prop.path, {prop.x, prop.y, prop.z}, {0, prop.yaw, 0},
                          {prop.scale, prop.scale, prop.scale}, {prop.r, prop.g, prop.b, 1}, prop.emissive);
            }
        }

        visibleIn = 0;
        // The animated pieces share a ground pivot. Body and gear stay planted while heads breathe.
        constexpr DirectX::XMFLOAT3 home{0.2f, 0.005f, -0.35f};
        constexpr DirectX::XMFLOAT3 facing{0, -22, 0};
        constexpr DirectX::XMFLOAT3 unit{1, 1, 1};
        constexpr DirectX::XMFLOAT4 white{1, 1, 1, 1};
        m_showcaseHeroBodyEntity =
            spawnMesh("RPG_Hero_Body", "Assets/Models/RPG/Oakhollow/rowan.obj", home, facing, unit, white, 0.17f);
        m_showcaseHeroHeadEntity =
            spawnMesh("RPG_Hero_Head", "Assets/Models/RPG/Oakhollow/rowan_head.obj", home, facing, unit, white, 0.18f);
        m_weaponEntity = spawnMesh("RPG_MainHand", Oakhollow::MainHand(10), home, facing, unit, white, 0.18f);
        m_shieldEntity =
            spawnMesh("RPG_OffHand", "Assets/Models/RPG/Oakhollow/shield.obj", home, facing, unit, white, 0.15f);

        constexpr std::array<DirectX::XMFLOAT4, 4> coats{
            {{1, 0.74f, 0.39f, 1}, {0.52f, 1, 0.83f, 1}, {0.63f, 0.81f, 1, 1}, {0.99f, 0.54f, 0.59f, 1}}};
        for (size_t i = 0; i < coats.size(); ++i)
        {
            const std::string name = "RPG_NPC_" + std::to_string(i);
            const DirectX::XMFLOAT3 yaw{0, i % 2 == 0 ? -18.0f : 37.0f, 0};
            m_showcaseNpcBodyEntities[i] =
                spawnMesh((name + "_Body").c_str(), "Assets/Models/RPG/Oakhollow/traveller.obj", {}, yaw, unit,
                          coats[i], 0.12f, false);
            m_showcaseNpcHeadEntities[i] =
                spawnMesh((name + "_Head").c_str(), "Assets/Models/RPG/Oakhollow/traveller_head.obj", {}, yaw, unit,
                          white, 0.13f, false);
        }

        constexpr DirectX::XMFLOAT3 enemy{1.85f, 0.005f, -0.15f};
        constexpr DirectX::XMFLOAT3 threat{0, 44, 0};
        const auto guard = Oakhollow::Appearance(0);
        m_showcaseEnemyBodyEntity =
            spawnMesh("RPG_CombatEnemy_Body", guard.body, enemy, threat, unit, {0.90f, 0.52f, 0.54f, 1}, 0.15f, false);
        m_showcaseEnemyHeadEntity =
            spawnMesh("RPG_CombatEnemy_Head", guard.head, enemy, threat, unit, {1, 0.77f, 0.71f, 1}, 0.22f, false);
        m_conditionEntity = spawnMesh("RPG_Condition", "Assets/Models/RPG/Oakhollow/condition.obj", enemy, {}, unit,
                                      white, 0.21f, false);
        m_healthEntity = spawnMesh("RPG_RemainingHP", "Assets/Models/RPG/Oakhollow/garnet.obj", {1.04f, 0.005f, -0.15f},
                                   {}, unit, white, 0.44f, false);

        m_showcaseBuilt = true;
    }

    void RPGWorldSetup::SyncShowcaseCamera()
    {
        // A host can add a main camera after the scene opens. Retire just our camera,
        // keeping the party and scenery alive. Never adopt a host ID into the owner list.
        auto& world = *m_showcaseWorld;
        using Native = Spark::NativeDiagnostics;
        const bool host = Native::WorldHasForeignMainCamera(world, m_showcaseNonce);
        if (m_showcaseCameraEntity != UINT32_MAX)
        {
            // A zero exclusion nonce includes this scene's camera. With no foreign main,
            // this also detects a camera demoted by the host between updates.
            if (!host && Native::WorldHasCamera(world, m_showcaseCameraEntity) &&
                Native::WorldHasForeignMainCamera(world, 0))
            {
                return;
            }
            (void)Native::WorldDestroyOwnedByNonce(world, m_showcaseCameraEntity, m_showcaseNonce);
            std::erase(m_showcaseEntities, m_showcaseCameraEntity);
            m_showcaseCameraEntity = UINT32_MAX;
        }
        if (host)
        {
            return;
        }
        const auto lifetime = m_showcaseLifetime.lock();
        if (!lifetime)
        {
            return;
        }
        const auto id = Native::WorldCreateCameraEntity(
            world, "RPG_ShowcaseCamera", RPGLandmarks::CameraPosition.data(), RPGLandmarks::CameraRotation.data(),
            RPGLandmarks::CameraFov, RPGLandmarks::CameraNear, RPGLandmarks::CameraFar, true);
        if (Native::WorldHasCamera(world, id))
        {
            Native::WorldAttachOwnerProbe(world, id, m_showcaseNonce, lifetime);
            m_showcaseCameraEntity = id;
            m_showcaseEntities.push_back(id);
        }
    }

    void RPGWorldSetup::SyncShowcaseScene(uint32_t activeAreaId, bool inCombat, const RPGNPCSystem* npcs)
    {
        SyncScene(activeAreaId, inCombat, npcs, nullptr);
    }

    void RPGWorldSetup::SyncShowcaseScene(const RPGDemoSession& session, const RPGNPCSystem& npcs)
    {
        SyncScene(session.GetCurrentAreaId(), session.IsInCombat(), &npcs, &session);
    }

    void RPGWorldSetup::SyncScene(uint32_t activeAreaId, bool inCombat, const RPGNPCSystem* npcs,
                                  const RPGDemoSession* session)
    {
        if (m_context && m_context->IsHeadless())
        {
            ClearShowcaseScene();
            return;
        }
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world)
        {
            ClearShowcaseScene();
            return;
        }

        // A registry reset can reuse an ID before the next update. Check ownership
        // before writing any of the cached transforms or visibility flags.
        if (!m_showcaseBuilt || m_showcaseWorld != world || !m_showcaseWorldAlive || !*m_showcaseWorldAlive ||
            !std::all_of(m_showcaseEntities.begin(), m_showcaseEntities.end(), [&](uint32_t id)
                         { return Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, id, m_showcaseNonce); }))
        {
            BuildShowcaseScene();
        }
        if (!m_showcaseBuilt)
        {
            return;
        }

        SyncShowcaseCamera();
        const DirectX::XMFLOAT4 groundTint = AreaGroundTint(activeAreaId);
        Spark::NativeDiagnostics::WorldSetMeshTint(*world, m_showcaseGroundEntity, groundTint.x, groundTint.y,
                                                   groundTint.z, groundTint.w);

        // Omitted rotation and scale leave the authored values intact.
        const auto moveEntity = [&](uint32_t entity, float x, float y, float z)
        {
            const float position[3] = {x, y, z};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position, nullptr, nullptr);
        };
        const auto show = [world](uint32_t id, bool visible)
        {
            if (Spark::NativeDiagnostics::WorldIsMeshVisible(*world, id) != visible)
            {
                Spark::NativeDiagnostics::WorldSetMeshVisible(*world, id, visible);
            }
        };
        const uint32_t area = Oakhollow::AreaBit(activeAreaId);
        if (m_visibleArea != area)
        {
            for (const auto& prop : m_areaProps)
            {
                show(prop.entity, (prop.areas & area) != 0);
            }
            // Interior stone and grass use the same atlas coordinates and walkable plane.
            const bool paved = (area & (Oakhollow::Crypt | Oakhollow::Castle)) != 0;
            const float plaza[4]{0.83f, 0.8f, 0.74f, 1};
            Spark::NativeDiagnostics::WorldSetMeshProperties(
                *world, m_showcasePlazaEntity, "Assets/Models/RPG/Oakhollow/square.obj",
                paved ? "Assets/Materials/RPG/Oakhollow/ashlar.json" : "Assets/Materials/RPG/Oakhollow/square.json",
                plaza, 0.06f, true, true);
            m_visibleArea = area;
        }
        const float breath = std::sin(m_worldTime * 2.4f);
        const float bodyHeight = 0.005f + 0.005f * breath;
        moveEntity(m_showcaseHeroBodyEntity, 0.2f, bodyHeight, -0.35f);
        moveEntity(m_weaponEntity, 0.2f, bodyHeight, -0.35f);
        moveEntity(m_shieldEntity, 0.2f, bodyHeight, -0.35f);
        moveEntity(m_showcaseHeroHeadEntity, 0.2f, bodyHeight + 0.018f * breath, -0.35f);
        const uint32_t mainHand = session ? session->GetEquippedItemId(ItemSlot::MainHand) : 10u;
        if (mainHand != m_mainHandId)
        {
            Spark::NativeDiagnostics::WorldSetMesh(*world, m_weaponEntity, Oakhollow::MainHand(mainHand), 0.18f,
                                                   mainHand != 0);
            m_mainHandId = mainHand;
        }
        show(m_shieldEntity, !session || session->GetEquippedItemId(ItemSlot::OffHand) != 0);

        // Stable by NPC ID across registry rehashes and reloads. Constrain the projection of wide-area
        // routes to small pockets clear of the signpost, well, brazier pair and encounter circle.
        constexpr std::array<DirectX::XMFLOAT3, 4> bases{
            {{-2.66f, 0.005f, 1.13f}, {3.97f, 0.005f, 0.32f}, {0.30f, 0.005f, 3.91f}, {5.82f, 0.005f, -0.87f}}};
        auto residents = npcs ? npcs->GetNPCsInArea(activeAreaId) : std::vector<const NPCData*>{};
        std::sort(residents.begin(), residents.end(),
                  [](const NPCData* a, const NPCData* b) { return a->npcId < b->npcId; });
        const size_t count = npcs ? std::min(residents.size(), bases.size()) : 2u;
        for (size_t i = 0; i < bases.size(); ++i)
        {
            show(m_showcaseNpcBodyEntities[i], i < count);
            show(m_showcaseNpcHeadEntities[i], i < count);
            if (i >= count)
            {
                continue;
            }
            const auto* resident = npcs ? residents[i] : nullptr;
            const float x = bases[i].x + (resident ? std::clamp(resident->posX * 0.004f, -0.23f, 0.23f) : 0.0f);
            const float z = bases[i].z + (resident ? std::clamp(resident->posZ * 0.004f, -0.19f, 0.19f) : 0.0f);
            const float bob = 0.017f * std::sin(m_worldTime * 2.0f + static_cast<float>(i) * 1.4f);
            moveEntity(m_showcaseNpcBodyEntities[i], x, bases[i].y, z);
            moveEntity(m_showcaseNpcHeadEntities[i], x, bases[i].y + bob, z);
        }

        const uint32_t enemyId = session ? session->GetActiveEnemyId() : 0u;
        if (inCombat && enemyId != m_enemyId)
        {
            const auto enemy = Oakhollow::Appearance(enemyId);
            Spark::NativeDiagnostics::WorldSetMesh(*world, m_showcaseEnemyBodyEntity, enemy.body, 0.15f, true);
            Spark::NativeDiagnostics::WorldSetMesh(*world, m_showcaseEnemyHeadEntity, enemy.head, 0.22f, true);
            m_enemyId = enemyId;
        }
        show(m_showcaseEnemyBodyEntity, inCombat);
        show(m_showcaseEnemyHeadEntity, inCombat);
        // A scene-only preview lacks a combatant's HP. Never draw a fictitious full bar.
        const float hp = session && inCombat ? Oakhollow::HealthFraction(session->GetActiveEnemyHealth(),
                                                                         session->GetActiveEnemyMaxHealth())
                                             : 0.0f;
        show(m_conditionEntity, hp > 0.0f);
        show(m_healthEntity, hp > 0.0f);
        if (inCombat)
        {
            moveEntity(m_showcaseEnemyHeadEntity, 1.85f, 0.005f + 0.023f * std::sin(m_worldTime * 3.8f), -0.15f);
        }
        if (hp > 0.0f)
        {
            // The local garnet starts at x=0, so the left edge stays fixed as health falls.
            const float scale[3]{hp, 1, 1};
            constexpr float start[3]{1.04f, 0.005f, -0.15f};
            Spark::NativeDiagnostics::WorldSetTransform(*world, m_healthEntity, start, nullptr, scale);
        }
    }

    void RPGWorldSetup::ClearShowcaseScene()
    {
        if (m_showcaseWorld && m_showcaseWorldAlive && *m_showcaseWorldAlive)
        {
            for (const uint32_t id : m_showcaseEntities)
            {
                (void)Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_showcaseWorld, id, m_showcaseNonce);
            }
        }
        m_showcaseWorldAlive.reset();
        m_showcaseNonce = 0;
        m_showcaseLifetime.reset();
        m_showcaseWorld = nullptr;
        m_showcaseEntities.clear();
        m_areaProps.clear();
        m_visibleArea = 0;
        m_mainHandId = UINT32_MAX;
        m_enemyId = UINT32_MAX;
        m_weaponEntity = UINT32_MAX;
        m_shieldEntity = UINT32_MAX;
        m_conditionEntity = UINT32_MAX;
        m_healthEntity = UINT32_MAX;
        m_showcaseCameraEntity = UINT32_MAX;
        m_showcaseGroundEntity = UINT32_MAX;
        m_showcasePlazaEntity = UINT32_MAX;
        m_showcaseHeroBodyEntity = UINT32_MAX;
        m_showcaseHeroHeadEntity = UINT32_MAX;
        m_showcaseNpcBodyEntities.fill(UINT32_MAX);
        m_showcaseNpcHeadEntities.fill(UINT32_MAX);
        m_showcaseEnemyBodyEntity = UINT32_MAX;
        m_showcaseEnemyHeadEntity = UINT32_MAX;
        m_showcaseBuilt = false;
    }

    const RPGAreaInfo* RPGWorldSetup::GetArea(uint32_t areaId) const
    {
        for (const auto& area : m_areas)
        {
            if (area.areaId == areaId)
            {
                return &area;
            }
        }
        return nullptr;
    }

    std::string RPGWorldSetup::GetAreaListString() const
    {
        std::ostringstream ss;
        ss << "=== RPG World Areas ===\n";
        for (const auto& area : m_areas)
        {
            ss << "[" << area.areaId << "] " << area.name << " (Lv" << area.suggestedLevel << ")";
            if (area.isSafeZone)
            {
                ss << " [Safe]";
            }
            ss << "\n    " << area.description << "\n";
            ss << "    Encounters: " << area.encounters.size();
            ss << " | Connections: ";
            for (size_t i = 0; i < area.connectedAreas.size(); ++i)
            {
                if (i > 0)
                {
                    ss << ", ";
                }
                const auto* connected = GetArea(area.connectedAreas[i]);
                ss << (connected ? connected->name : "?");
            }
            ss << "\n";
        }
        return ss.str();
    }

    void RPGWorldSetup::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("RPG World"))
        {
            return;
        }

        ImGui::Text("World Time: %.1f s", m_worldTime);
        ImGui::Text("Areas: %zu", m_areas.size());
        ImGui::Separator();

        for (const auto& area : m_areas)
        {
            ImGui::PushID(static_cast<int>(area.areaId));
            if (ImGui::TreeNode(area.name.c_str()))
            {
                ImGui::Text("ID: %u | Level: %d", area.areaId, area.suggestedLevel);
                ImGui::Text("Safe Zone: %s", area.isSafeZone ? "Yes" : "No");
                ImGui::TextWrapped("%s", area.description.c_str());
                ImGui::Text("Bounds: (%.0f,%.0f,%.0f)-(%.0f,%.0f,%.0f)", area.boundsMinX, area.boundsMinY,
                            area.boundsMinZ, area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ);

                if (!area.encounters.empty() && ImGui::TreeNode("Encounters"))
                {
                    for (const auto& enc : area.encounters)
                    {
                        ImGui::Text("%s (Lv%d-%d, weight:%.1f)", enc.enemyName.c_str(), enc.minLevel, enc.maxLevel,
                                    enc.spawnWeight);
                    }
                    ImGui::TreePop();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
#endif
    }

} // namespace RPG
