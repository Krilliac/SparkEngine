/**
 * @file RPGWorldSetup.cpp
 * @brief RPG world areas, encounter tables, and streaming registration
 */

#include "RPGWorldSetup.h"
#include "RPGLandmarks.h"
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

        auto spawnMesh = [&](const char* name, const char* meshPath, const DirectX::XMFLOAT3& pos,
                             const DirectX::XMFLOAT3& rot, const DirectX::XMFLOAT3& scale,
                             const DirectX::XMFLOAT4& tint, float emissive = 0.0f, bool visible = true) -> uint32_t
        {
            const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, name);
            const float position[3] = {pos.x, pos.y, pos.z};
            const float rotation[3] = {rot.x, rot.y, rot.z};
            const float scaling[3] = {scale.x, scale.y, scale.z};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position, rotation, scaling);
            Spark::NativeDiagnostics::WorldSetMesh(*world, entity, meshPath, emissive, visible);
            Spark::NativeDiagnostics::WorldSetMeshTint(*world, entity, tint.x, tint.y, tint.z, tint.w);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, m_showcaseNonce, lifetime);
            m_showcaseEntities.push_back(entity);
            return entity;
        };

        // Main showcase camera framed so the 3D diorama sits clearly on the center/right beside the RPG HUD.
        const auto existingCameras = Spark::NativeDiagnostics::WorldGetCameraEntities(*world);
        m_showcaseCameraEntity = Spark::NativeDiagnostics::WorldEnsureMainCamera(
            *world, "RPG_ShowcaseCamera", RPGLandmarks::CameraPosition.data(), RPGLandmarks::CameraRotation.data(),
            RPGLandmarks::CameraFov, RPGLandmarks::CameraNear, RPGLandmarks::CameraFar);
        // The SDK may reuse a host camera; only a newly created camera belongs to this showcase.
        if (m_showcaseCameraEntity != UINT32_MAX &&
            std::find(existingCameras.begin(), existingCameras.end(), m_showcaseCameraEntity) == existingCameras.end())
        {
            m_ownsCamera = true;
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, m_showcaseCameraEntity, m_showcaseNonce, lifetime);
            m_showcaseEntities.push_back(m_showcaseCameraEntity);
        }

        // Area-themed ground plane + cobblestone plaza slab.
        m_showcaseGroundEntity = spawnMesh("RPG_Ground", "__spark_primitive_ground__.obj", {0.0f, 0.0f, 0.0f},
                                           {0.0f, 0.0f, 0.0f}, {60.0f, 1.0f, 60.0f}, AreaGroundTint(1));
        m_showcasePlazaEntity = spawnMesh("RPG_CobblestonePlaza", "__spark_primitive_Cube.obj", {1.5f, -0.045f, 2.7f},
                                          {0.0f, 0.0f, 0.0f}, {14.0f, 0.10f, 14.0f}, {0.53f, 0.44f, 0.32f, 1.0f});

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

        // Hero silhouette (royal blue tunic + gold crown/helm).
        m_showcaseHeroBodyEntity = spawnMesh("RPG_Hero_Body", "__spark_primitive_Cylinder.obj", {0.2f, 0.68f, -0.35f},
                                             {0.0f, 28.0f, 0.0f}, {0.62f, 1.36f, 0.62f}, {0.24f, 0.56f, 0.92f, 1.0f});
        m_showcaseHeroHeadEntity = spawnMesh("RPG_Hero_Head", "__spark_primitive_Sphere.obj", {0.2f, 1.58f, -0.35f},
                                             {0.0f, 0.0f, 0.0f}, {0.48f, 0.48f, 0.48f}, {0.94f, 0.78f, 0.28f, 1.0f});

        // Area NPC silhouettes (warm amber / emerald / copper tints).
        constexpr std::array<DirectX::XMFLOAT3, 3> kNpcBasePos = {{
            {-1.8f, 0.65f, 2.3f},
            {3.3f, 0.65f, 0.9f},
            {0.35f, 0.65f, 4.4f},
        }};
        constexpr std::array<DirectX::XMFLOAT4, 3> kNpcTints = {{
            {0.88f, 0.62f, 0.22f, 1.0f},
            {0.22f, 0.72f, 0.46f, 1.0f},
            {0.78f, 0.48f, 0.26f, 1.0f},
        }};
        for (size_t i = 0; i < 3; ++i)
        {
            const std::string bodyName = "RPG_NPC_" + std::to_string(i) + "_Body";
            const std::string headName = "RPG_NPC_" + std::to_string(i) + "_Head";
            m_showcaseNpcBodyEntities[i] = spawnMesh(bodyName.c_str(), "__spark_primitive_Cylinder.obj", kNpcBasePos[i],
                                                     {0.0f, 0.0f, 0.0f}, {0.58f, 1.30f, 0.58f}, kNpcTints[i]);
            m_showcaseNpcHeadEntities[i] =
                spawnMesh(headName.c_str(), "__spark_primitive_Sphere.obj", {kNpcBasePos[i].x, 1.52f, kNpcBasePos[i].z},
                          {0.0f, 0.0f, 0.0f}, {0.44f, 0.44f, 0.44f}, {0.93f, 0.80f, 0.64f, 1.0f});
        }

        // Active combat enemy silhouette (crimson, visible only during active encounters).
        m_showcaseEnemyBodyEntity =
            spawnMesh("RPG_CombatEnemy_Body", "__spark_primitive_Cylinder.obj", {1.85f, 0.78f, -0.15f},
                      {0.0f, -135.0f, 0.0f}, {0.78f, 1.56f, 0.78f}, {0.90f, 0.22f, 0.20f, 1.0f}, 0.15f, false);
        m_showcaseEnemyHeadEntity =
            spawnMesh("RPG_CombatEnemy_Head", "__spark_primitive_Sphere.obj", {1.85f, 1.80f, -0.15f},
                      {0.0f, 0.0f, 0.0f}, {0.58f, 0.58f, 0.58f}, {0.96f, 0.30f, 0.18f, 1.0f}, 0.30f, false);

        m_showcaseBuilt = true;
    }

    void RPGWorldSetup::SyncShowcaseScene(uint32_t activeAreaId, bool inCombat, const RPGNPCSystem* npcs)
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
            !Spark::NativeDiagnostics::WorldHasCamera(*world, m_showcaseCameraEntity) ||
            (!m_ownsCamera && !Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, m_showcaseNonce)) ||
            !std::all_of(m_showcaseEntities.begin(), m_showcaseEntities.end(), [&](uint32_t id)
                         { return Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, id, m_showcaseNonce); }))
        {
            BuildShowcaseScene();
        }
        if (!m_showcaseBuilt)
        {
            return;
        }

        const DirectX::XMFLOAT4 groundTint = AreaGroundTint(activeAreaId);
        Spark::NativeDiagnostics::WorldSetMeshTint(*world, m_showcaseGroundEntity, groundTint.x, groundTint.y,
                                                   groundTint.z, groundTint.w);

        // Omitted rotation and scale leave the authored values intact.
        const auto moveEntity = [&](uint32_t entity, float x, float y, float z)
        {
            const float position[3] = {x, y, z};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position, nullptr, nullptr);
        };
        const float heroBob = 0.03f * std::sin(m_worldTime * 2.4f);
        moveEntity(m_showcaseHeroBodyEntity, 0.2f, 0.68f + heroBob, -0.35f);
        moveEntity(m_showcaseHeroHeadEntity, 0.2f, 1.58f + heroBob, -0.35f);

        constexpr std::array<DirectX::XMFLOAT3, 3> kNpcBasePos = {{
            {-1.8f, 0.65f, 2.3f},
            {3.3f, 0.65f, 0.9f},
            {0.35f, 0.65f, 4.4f},
        }};
        const std::vector<const NPCData*> areaNpcs =
            npcs ? npcs->GetNPCsInArea(activeAreaId) : std::vector<const NPCData*>{};
        const size_t visibleNpcs =
            npcs ? std::max<size_t>(1u, std::min<size_t>(areaNpcs.size(), 3u)) : static_cast<size_t>(2u);

        for (size_t i = 0; i < 3; ++i)
        {
            const bool show = i < visibleNpcs;
            float offsetX = 0.35f * std::sin(m_worldTime * 0.8f + static_cast<float>(i) * 2.1f);
            float offsetZ = 0.25f * std::cos(m_worldTime * 0.7f + static_cast<float>(i) * 1.7f);
            if (i < areaNpcs.size() && areaNpcs[i])
            {
                offsetX += std::clamp(areaNpcs[i]->posX * 0.02f, -0.8f, 0.8f);
                offsetZ += std::clamp(areaNpcs[i]->posZ * 0.02f, -0.8f, 0.8f);
            }
            const float bob = 0.03f * std::sin(m_worldTime * 2.0f + static_cast<float>(i) * 1.4f);

            const uint32_t bodyEntity = m_showcaseNpcBodyEntities[i];
            const uint32_t headEntity = m_showcaseNpcHeadEntities[i];
            moveEntity(bodyEntity, kNpcBasePos[i].x + offsetX, kNpcBasePos[i].y + bob, kNpcBasePos[i].z + offsetZ);
            moveEntity(headEntity, kNpcBasePos[i].x + offsetX, 1.52f + bob, kNpcBasePos[i].z + offsetZ);
            if (Spark::NativeDiagnostics::WorldIsMeshVisible(*world, bodyEntity) != show)
            {
                Spark::NativeDiagnostics::WorldSetMesh(*world, bodyEntity, "__spark_primitive_Cylinder.obj", 0.0f,
                                                       show);
            }
            if (Spark::NativeDiagnostics::WorldIsMeshVisible(*world, headEntity) != show)
            {
                Spark::NativeDiagnostics::WorldSetMesh(*world, headEntity, "__spark_primitive_Sphere.obj", 0.0f, show);
            }
        }

        const float enemyBob = inCombat ? 0.05f * std::sin(m_worldTime * 3.8f) : 0.0f;
        moveEntity(m_showcaseEnemyBodyEntity, 1.85f, 0.78f + enemyBob, -0.15f);
        moveEntity(m_showcaseEnemyHeadEntity, 1.85f, 1.80f + enemyBob, -0.15f);
        if (Spark::NativeDiagnostics::WorldIsMeshVisible(*world, m_showcaseEnemyBodyEntity) != inCombat)
        {
            Spark::NativeDiagnostics::WorldSetMesh(*world, m_showcaseEnemyBodyEntity, "__spark_primitive_Cylinder.obj",
                                                   0.15f, inCombat);
        }
        if (Spark::NativeDiagnostics::WorldIsMeshVisible(*world, m_showcaseEnemyHeadEntity) != inCombat)
        {
            Spark::NativeDiagnostics::WorldSetMesh(*world, m_showcaseEnemyHeadEntity, "__spark_primitive_Sphere.obj",
                                                   0.30f, inCombat);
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
        m_ownsCamera = false;
        m_showcaseWorld = nullptr;
        m_showcaseEntities.clear();
        m_showcaseCameraEntity = UINT32_MAX;
        m_showcaseGroundEntity = UINT32_MAX;
        m_showcasePlazaEntity = UINT32_MAX;
        m_showcaseHeroBodyEntity = UINT32_MAX;
        m_showcaseHeroHeadEntity = UINT32_MAX;
        m_showcaseNpcBodyEntities = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
        m_showcaseNpcHeadEntities = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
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
