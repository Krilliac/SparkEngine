/**
 * @file RPGWorldSetup.cpp
 * @brief RPG world areas, encounter tables, and streaming registration
 */

#include "RPGWorldSetup.h"
#include "NPC/RPGNPCSystem.h"
#include "Engine/ECS/Components.h"
#include <Spark/ModuleLog.h>
#include "Engine/Streaming/SeamlessAreaManager.h"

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
                                 "Assets/Models/RPG/Kit/barrel.obj"};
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
        dungeon.propMeshPaths = {"Assets/Models/RPG/Kit/wall_sconce.obj", "Assets/Models/RPG/Kit/treasure_chest.obj",
                                 "Assets/Models/RPG/Kit/barrel.obj"};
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
        castle.propMeshPaths = {"Assets/Models/RPG/Kit/wall_sconce.obj", "Assets/Models/RPG/Kit/treasure_chest.obj",
                                "Assets/Models/RPG/Kit/barrel.obj"};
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
        auto* streamingMgr = m_context ? m_context->GetAreaStreaming() : nullptr;
        if (!streamingMgr)
        {
            streamingMgr = &Spark::Streaming::SeamlessAreaManager::GetInstance();
        }

        for (const auto& area : m_areas)
        {
            Spark::Streaming::AreaDefinition def{};
            def.areaId = area.areaId;
            def.name = area.name;
            def.boundsMin = {area.boundsMinX, area.boundsMinY, area.boundsMinZ};
            def.boundsMax = {area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ};
            // No scenePath: SeamlessAreaManager streams an area from its manifest. The Blender kit
            // (tools/blender/author_rpg_kit.py) is listed per area as complete literals so
            // tools/check-module-asset-refs.py can prove each file exists.
            def.priority = area.isSafeZone ? 2 : 1;

            Spark::Streaming::SceneManifest manifest;
            manifest.name = area.name;
            manifest.meshPaths = area.propMeshPaths;

            streamingMgr->RegisterArea(def, std::move(manifest));
        }

        Spark::ModuleLog::Info(m_context, "RPG areas registered with SeamlessAreaManager");
        Spark::ModuleLog::Info(m_context, "[RPG World] Registered areas with SeamlessAreaManager");
    }

    void RPGWorldSetup::ConfigureOriginRebasing()
    {
        m_originSystem.SetRebasingThreshold(3000.0f);
        m_originSystem.SetEnabled(true);

        Spark::ModuleLog::Info(m_context, "RPG origin rebasing enabled (threshold: 3000m)");
        Spark::ModuleLog::Info(m_context, "[RPG World] Origin rebasing enabled (threshold: 3000m)");
    }

    void RPGWorldSetup::Update(float deltaTime)
    {
        if (!m_initialized || !(deltaTime > 0.0f))
        {
            return;
        }

        m_worldTime += deltaTime;

        // The engine lifecycle owns the host service tick. Standalone tests that
        // use the per-image fallback own that fallback's tick locally.
        if (!m_context || !m_context->GetAreaStreaming())
        {
            Spark::Streaming::SeamlessAreaManager::GetInstance().Update(deltaTime);
        }
    }

    void RPGWorldSetup::Shutdown()
    {
        if (!m_initialized)
        {
            ClearShowcaseScene();
            return;
        }

        ClearShowcaseScene();

        auto* streamingMgr = m_context ? m_context->GetAreaStreaming() : nullptr;
        if (!streamingMgr)
        {
            streamingMgr = &Spark::Streaming::SeamlessAreaManager::GetInstance();
        }
        for (const auto& area : m_areas)
        {
            streamingMgr->UnregisterArea(area.areaId);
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

        auto spawnMesh = [&](const char* name, const char* meshPath, const DirectX::XMFLOAT3& pos,
                             const DirectX::XMFLOAT3& rot, const DirectX::XMFLOAT3& scale,
                             const DirectX::XMFLOAT4& tint, float emissive = 0.0f, bool visible = true) -> uint32_t
        {
            const EntityID entity = world->CreateEntity(name);
            world->AddComponent<Transform>(entity, Transform{pos, rot, scale});
            MeshRenderer& mr = world->AddComponent<MeshRenderer>(entity);
            mr.meshPath = meshPath;
            mr.baseColorTint = tint;
            mr.emissive = emissive;
            mr.visible = visible;
            mr.worldMatrixDirty = true;
            const auto rawId = static_cast<uint32_t>(entity);
            m_showcaseEntities.push_back(rawId);
            return rawId;
        };

        // Main showcase camera framed so the 3D diorama sits clearly on the center/right beside the RPG HUD.
        {
            const EntityID camEntity = world->CreateEntity("RPG_ShowcaseCamera");
            world->AddComponent<Transform>(camEntity,
                                           Transform{{-3.5f, 7.2f, -13.5f}, {23.0f, 14.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
            Camera& cam = world->AddComponent<Camera>(camEntity);
            cam.fov = 55.0f;
            cam.nearPlane = 0.2f;
            cam.farPlane = 500.0f;
            cam.isMainCamera = true;
            m_showcaseCameraEntity = static_cast<uint32_t>(camEntity);
            m_showcaseEntities.push_back(m_showcaseCameraEntity);
        }

        // Area-themed ground plane + cobblestone plaza slab.
        m_showcaseGroundEntity = spawnMesh("RPG_Ground", "__spark_primitive_ground__.obj", {0.0f, 0.0f, 0.0f},
                                           {0.0f, 0.0f, 0.0f}, {60.0f, 1.0f, 60.0f}, AreaGroundTint(1));
        m_showcasePlazaEntity = spawnMesh("RPG_CobblestonePlaza", "__spark_primitive_Cube.obj", {1.5f, -0.04f, 1.5f},
                                          {0.0f, 0.0f, 0.0f}, {13.0f, 0.10f, 13.0f}, {0.48f, 0.45f, 0.40f, 1.0f});

        // Authored Blender OBJ landmarks arranged around {1.5f, 0.0f, 2.5f}.
        spawnMesh("RPG_VillageWell", "Assets/Models/RPG/Kit/village_well.obj", {1.5f, 0.0f, 2.8f}, {0.0f, 18.0f, 0.0f},
                  {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_QuestSignpost", "Assets/Models/RPG/Kit/quest_signpost.obj", {-1.3f, 0.0f, 0.8f},
                  {0.0f, -26.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_A", "Assets/Models/RPG/Kit/barrel.obj", {4.4f, 0.0f, 1.8f}, {0.0f, 14.0f, 0.0f},
                  {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_B", "Assets/Models/RPG/Kit/barrel.obj", {5.15f, 0.0f, 2.35f}, {0.0f, -32.0f, 0.0f},
                  {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_Barrel_C", "Assets/Models/RPG/Kit/barrel.obj", {4.75f, 0.85f, 2.1f}, {0.0f, 41.0f, 0.0f},
                  {0.95f, 0.95f, 0.95f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_TreasureChest", "Assets/Models/RPG/Kit/treasure_chest.obj", {3.5f, 0.0f, 4.7f},
                  {0.0f, -145.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});

        // Stone archway pillars + lintel with mounted wall sconce torches.
        spawnMesh("RPG_ArchPillar_Left", "__spark_primitive_Cube.obj", {-1.2f, 1.6f, 6.2f}, {0.0f, 0.0f, 0.0f},
                  {0.85f, 3.2f, 0.85f}, {0.42f, 0.40f, 0.44f, 1.0f});
        spawnMesh("RPG_ArchPillar_Right", "__spark_primitive_Cube.obj", {4.2f, 1.6f, 6.2f}, {0.0f, 0.0f, 0.0f},
                  {0.85f, 3.2f, 0.85f}, {0.42f, 0.40f, 0.44f, 1.0f});
        spawnMesh("RPG_ArchLintel", "__spark_primitive_Cube.obj", {1.5f, 3.45f, 6.2f}, {0.0f, 0.0f, 0.0f},
                  {6.5f, 0.62f, 1.05f}, {0.46f, 0.44f, 0.48f, 1.0f});
        spawnMesh("RPG_WallSconce_Left", "Assets/Models/RPG/Kit/wall_sconce.obj", {-1.2f, 2.1f, 5.72f},
                  {0.0f, 180.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_WallSconce_Right", "Assets/Models/RPG/Kit/wall_sconce.obj", {4.2f, 2.1f, 5.72f},
                  {0.0f, 180.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
        spawnMesh("RPG_TorchFlame_Left", "__spark_primitive_Sphere.obj", {-1.2f, 2.38f, 5.62f}, {0.0f, 0.0f, 0.0f},
                  {0.22f, 0.28f, 0.22f}, {1.0f, 0.65f, 0.20f, 1.0f}, 0.85f);
        spawnMesh("RPG_TorchFlame_Right", "__spark_primitive_Sphere.obj", {4.2f, 2.38f, 5.62f}, {0.0f, 0.0f, 0.0f},
                  {0.22f, 0.28f, 0.22f}, {1.0f, 0.65f, 0.20f, 1.0f}, 0.85f);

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
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world)
        {
            return;
        }

        const auto camEntity = static_cast<EntityID>(m_showcaseCameraEntity);
        if (!m_showcaseBuilt || m_showcaseWorld != world || !world->GetRegistry().valid(camEntity) ||
            !world->GetComponent<Camera>(camEntity))
        {
            BuildShowcaseScene();
        }
        if (!m_showcaseBuilt)
        {
            return;
        }

        if (auto* groundMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcaseGroundEntity)))
        {
            groundMr->baseColorTint = AreaGroundTint(activeAreaId);
        }

        const float heroBob = 0.03f * std::sin(m_worldTime * 2.4f);
        if (auto* heroBodyT = world->GetComponent<Transform>(static_cast<EntityID>(m_showcaseHeroBodyEntity)))
        {
            heroBodyT->position.y = 0.68f + heroBob;
            if (auto* mr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcaseHeroBodyEntity)))
            {
                mr->worldMatrixDirty = true;
            }
        }
        if (auto* heroHeadT = world->GetComponent<Transform>(static_cast<EntityID>(m_showcaseHeroHeadEntity)))
        {
            heroHeadT->position.y = 1.58f + heroBob;
            if (auto* mr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcaseHeroHeadEntity)))
            {
                mr->worldMatrixDirty = true;
            }
        }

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

            const auto bodyEntity = static_cast<EntityID>(m_showcaseNpcBodyEntities[i]);
            const auto headEntity = static_cast<EntityID>(m_showcaseNpcHeadEntities[i]);
            if (auto* bodyT = world->GetComponent<Transform>(bodyEntity))
            {
                bodyT->position = {kNpcBasePos[i].x + offsetX, kNpcBasePos[i].y + bob, kNpcBasePos[i].z + offsetZ};
            }
            if (auto* bodyMr = world->GetComponent<MeshRenderer>(bodyEntity))
            {
                bodyMr->visible = show;
                bodyMr->worldMatrixDirty = true;
            }
            if (auto* headT = world->GetComponent<Transform>(headEntity))
            {
                headT->position = {kNpcBasePos[i].x + offsetX, 1.52f + bob, kNpcBasePos[i].z + offsetZ};
            }
            if (auto* headMr = world->GetComponent<MeshRenderer>(headEntity))
            {
                headMr->visible = show;
                headMr->worldMatrixDirty = true;
            }
        }

        const float enemyBob = inCombat ? 0.05f * std::sin(m_worldTime * 3.8f) : 0.0f;
        const auto enemyBody = static_cast<EntityID>(m_showcaseEnemyBodyEntity);
        const auto enemyHead = static_cast<EntityID>(m_showcaseEnemyHeadEntity);
        if (auto* bodyT = world->GetComponent<Transform>(enemyBody))
        {
            bodyT->position.y = 0.78f + enemyBob;
        }
        if (auto* bodyMr = world->GetComponent<MeshRenderer>(enemyBody))
        {
            bodyMr->visible = inCombat;
            bodyMr->worldMatrixDirty = true;
        }
        if (auto* headT = world->GetComponent<Transform>(enemyHead))
        {
            headT->position.y = 1.80f + enemyBob;
        }
        if (auto* headMr = world->GetComponent<MeshRenderer>(enemyHead))
        {
            headMr->visible = inCombat;
            headMr->worldMatrixDirty = true;
        }
    }

    void RPGWorldSetup::ClearShowcaseScene()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_showcaseWorld)
        {
            for (const uint32_t rawId : m_showcaseEntities)
            {
                const auto entity = static_cast<EntityID>(rawId);
                if (world->GetRegistry().valid(entity))
                {
                    world->DestroyEntity(entity);
                }
            }
        }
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
