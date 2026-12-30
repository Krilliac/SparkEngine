/**
 * @file RPGWorldSetup.h
 * @brief Defines RPG world areas, connections, and encounter tables
 * @author Spark Engine Team
 * @date 2026
 *
 * Sets up the RPG world with 5 areas (Village, Forest, Dungeon, Castle, Swamp),
 * connections between them for seamless transitions, and per-area enemy
 * encounter tables. Integrates with SeamlessAreaManager for streaming.
 */

#pragma once

#include "Spark/IEngineContext.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace RPG
{
    class RPGNPCSystem;
    class RPGDemoSession;

    /// @brief An enemy type that can spawn in an area
    struct EncounterEntry
    {
        uint32_t enemyId = 0;
        std::string enemyName;
        int minLevel = 1;
        int maxLevel = 5;
        float spawnWeight = 1.0f; ///< Relative probability
    };

    /// @brief Describes a single RPG world area
    struct RPGAreaInfo
    {
        uint32_t areaId = 0;
        std::string name;
        std::string description;
        float boundsMinX = 0.0f;
        float boundsMinY = 0.0f;
        float boundsMinZ = 0.0f;
        float boundsMaxX = 0.0f;
        float boundsMaxY = 0.0f;
        float boundsMaxZ = 0.0f;
        int suggestedLevel = 1;
        bool isSafeZone = false;
        std::vector<uint32_t> connectedAreas; ///< IDs of adjacent areas
        std::vector<EncounterEntry> encounters;
        std::vector<std::string> propMeshPaths; ///< Kit meshes streamed with the area (complete Assets/ paths)
    };

    /**
     * @brief World area registry, connections, and streaming configuration
     * Game-thread only; borrows the context/world and owns only its showcase entities.
     * Initialization creates no entities. Scene construction allocates; sync keeps a small
     * fixed entity set and allocates the NPC query result. Not copyable or movable because
     * entity ownership and the borrowed world must remain together.
     */
    class RPGWorldSetup
    {
      public:
        RPGWorldSetup() = default;
        ~RPGWorldSetup() = default;
        RPGWorldSetup(const RPGWorldSetup&) = delete;
        RPGWorldSetup& operator=(const RPGWorldSetup&) = delete;
        RPGWorldSetup(RPGWorldSetup&&) = delete;
        RPGWorldSetup& operator=(RPGWorldSetup&&) = delete;

        bool Initialize(Spark::IEngineContext* context);
        void Update(float deltaTime);
        void Shutdown();
        void RenderDebugUI();

        size_t GetAreaCount() const { return m_areas.size(); }
        const std::vector<RPGAreaInfo>& GetAreas() const { return m_areas; }
        const RPGAreaInfo* GetArea(uint32_t areaId) const;
        std::string GetAreaListString() const;

        /// @brief Stage or update the live 3D showcase diorama in IEngineContext::GetWorld() (never called by Initialize).
        void SyncShowcaseScene(uint32_t activeAreaId, bool inCombat, const RPGNPCSystem* npcs = nullptr);

        /// @brief Project actual equipment, current encounter and remaining HP into the same owned world.
        void SyncShowcaseScene(const RPGDemoSession& session, const RPGNPCSystem& npcs);

        /// @brief Destroy all owned 3D showcase entities from IEngineContext::GetWorld().
        void ClearShowcaseScene();

        bool HasShowcaseScene() const { return m_showcaseBuilt; }

      private:
        void DefineWorldAreas();
        void RegisterAreasWithStreaming();
        void ConfigureOriginRebasing();
        void BuildShowcaseScene();
        void SyncShowcaseCamera();
        void SyncScene(uint32_t areaId, bool inCombat, const RPGNPCSystem* npcs, const RPGDemoSession* session);

        struct AreaProp
        {
            uint32_t entity;
            uint32_t areas;
        };
        std::vector<AreaProp> m_areaProps;
        uint32_t m_visibleArea{0};
        uint32_t m_mainHandId{UINT32_MAX};
        uint32_t m_enemyId{UINT32_MAX};
        uint32_t m_weaponEntity{UINT32_MAX};
        uint32_t m_shieldEntity{UINT32_MAX};
        uint32_t m_conditionEntity{UINT32_MAX};
        uint32_t m_healthEntity{UINT32_MAX};

        Spark::IEngineContext* m_context{nullptr};
        std::vector<RPGAreaInfo> m_areas;
        ::World* m_showcaseWorld{nullptr};
        std::shared_ptr<bool> m_showcaseWorldAlive;
        uint64_t m_showcaseNonce{0};
        // Keep the token weak here so the final ECS probe still reports world destruction.
        std::weak_ptr<void> m_showcaseLifetime;
        std::vector<uint32_t> m_showcaseEntities;
        uint32_t m_showcaseCameraEntity{UINT32_MAX};
        uint32_t m_showcaseGroundEntity{UINT32_MAX};
        uint32_t m_showcasePlazaEntity{UINT32_MAX};
        uint32_t m_showcaseHeroBodyEntity{UINT32_MAX};
        uint32_t m_showcaseHeroHeadEntity{UINT32_MAX};
        std::array<uint32_t, 4> m_showcaseNpcBodyEntities{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        std::array<uint32_t, 4> m_showcaseNpcHeadEntities{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        uint32_t m_showcaseEnemyBodyEntity{UINT32_MAX};
        uint32_t m_showcaseEnemyHeadEntity{UINT32_MAX};
        bool m_showcaseBuilt{false};
        float m_worldTime{0.0f};
        bool m_initialized{false};
    };

} // namespace RPG
