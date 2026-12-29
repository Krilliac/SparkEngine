/**
 * @file ARPGActorPresentation.cpp
 * @brief Hero and monster actors mirrored into the ECS World via the public SDK bridge
 */

#include "ARPGActorPresentation.h"

#include "ARPGDemoEncounter.h"
#include "Hero/ARPGHeroSystem.h"
#include "Monster/ARPGMonsterSystem.h"
#include <Spark/IEngineContext.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <string>
#include <string_view>
#include <vector>

namespace ARPG
{
    namespace
    {
        // Crypt layout (see ARPGDungeonSystem::PlaceCryptKit): the hero enters at the origin looking down -Z.
        // Ordinary targets meet the hero in the aisle before the spike trap (z = -7); bosses hold the arena
        // between the necrotic pillars, in front of the portal gate (z = -14).
        constexpr float AISLE_Z = -4.5f;
        constexpr float AISLE_SPACING = 1.6f;
        constexpr float ARENA_Z = -10.5f;
        constexpr float ARENA_SPACING = 2.2f;
        constexpr float HERO_YAW_DEGREES = 180.0f;  ///< Mesh front is +Z; the hero faces into the dungeon (-Z).
        constexpr float MONSTER_YAW_DEGREES = 0.0f; ///< Monsters face back toward the entrance (+Z).
        constexpr float HERO_TINT[4] = {0.28f, 0.68f, 0.98f, 1.0f};

        bool HoldsArena(ARPGMonsterRank rank)
        {
            return rank == ARPGMonsterRank::Boss || rank == ARPGMonsterRank::MiniBoss;
        }

        /// Stronger ranks read as bigger silhouettes.
        float ScaleForRank(ARPGMonsterRank rank)
        {
            switch (rank)
            {
            case ARPGMonsterRank::Champion:
                return 1.15f;
            case ARPGMonsterRank::Elite:
                return 1.3f;
            case ARPGMonsterRank::MiniBoss:
                return 1.45f;
            case ARPGMonsterRank::Boss:
                return 1.6f;
            default:
                return 1.0f;
            }
        }

        void TintForRank(ARPGMonsterRank rank, float outTint[4], float& outEmissive)
        {
            switch (rank)
            {
            case ARPGMonsterRank::Champion:
                outTint[0] = 0.94f;
                outTint[1] = 0.42f;
                outTint[2] = 0.18f;
                outTint[3] = 1.0f;
                outEmissive = 0.10f;
                break;
            case ARPGMonsterRank::Elite:
                outTint[0] = 0.98f;
                outTint[1] = 0.70f;
                outTint[2] = 0.18f;
                outTint[3] = 1.0f;
                outEmissive = 0.20f;
                break;
            case ARPGMonsterRank::MiniBoss:
                outTint[0] = 0.78f;
                outTint[1] = 0.28f;
                outTint[2] = 0.92f;
                outTint[3] = 1.0f;
                outEmissive = 0.25f;
                break;
            case ARPGMonsterRank::Boss:
                outTint[0] = 0.62f;
                outTint[1] = 0.24f;
                outTint[2] = 0.98f;
                outTint[3] = 1.0f;
                outEmissive = 0.35f;
                break;
            default:
                outTint[0] = 0.88f;
                outTint[1] = 0.22f;
                outTint[2] = 0.24f;
                outTint[3] = 1.0f;
                outEmissive = 0.0f;
                break;
            }
        }

        /// X offset of slot @p index when @p count actors share one row, centred on the aisle.
        float RowOffset(size_t index, size_t count, float spacing)
        {
            return (static_cast<float>(index) - static_cast<float>(count - 1) * 0.5f) * spacing;
        }

        bool IsLive(::World& world, uint32_t entityId)
        {
            return Spark::NativeDiagnostics::WorldIsEntityValid(world, entityId);
        }

        /// Returns the actor entity, creating it with its mesh and tint when it is missing or was destroyed.
        uint32_t EnsureActor(::World& world, std::optional<uint32_t>& cachedEntity, std::string_view name,
                             const float tint[4], float emissive)
        {
            if (cachedEntity && IsLive(world, *cachedEntity))
            {
                if (Spark::NativeDiagnostics::WorldGetMeshPath(world, *cachedEntity).empty())
                {
                    Spark::NativeDiagnostics::WorldSetMesh(world, *cachedEntity, ARPGActorPresentation::ActorMeshPath,
                                                           emissive, true);
                    Spark::NativeDiagnostics::WorldSetMeshTint(world, *cachedEntity, tint[0], tint[1], tint[2],
                                                               tint[3]);
                }
                return *cachedEntity;
            }

            const uint32_t entityId = Spark::NativeDiagnostics::WorldCreateEntity(world, name);
            Spark::NativeDiagnostics::WorldSetMesh(world, entityId, ARPGActorPresentation::ActorMeshPath, emissive,
                                                   true);
            Spark::NativeDiagnostics::WorldSetMeshTint(world, entityId, tint[0], tint[1], tint[2], tint[3]);
            cachedEntity = entityId;
            return entityId;
        }

        void ApplyPose(::World& world, uint32_t entityId, const float position[3], float yawDegrees, float scale)
        {
            float curPos[3]{};
            float curRot[3]{};
            float curScale[3]{};
            if (Spark::NativeDiagnostics::WorldGetTransform(world, entityId, curPos, curRot, curScale) &&
                curPos[0] == position[0] && curPos[1] == position[1] && curPos[2] == position[2] &&
                curRot[1] == yawDegrees && curScale[0] == scale)
            {
                return;
            }
            const float rot[3] = {0.0f, yawDegrees, 0.0f};
            const float scl[3] = {scale, scale, scale};
            Spark::NativeDiagnostics::WorldSetTransform(world, entityId, position, rot, scl);
        }

        void ApplyHealth(::World& world, uint32_t entityId, float health, float maxHealth)
        {
            // The hero and monster systems already resolved any death. Marking deathProcessed when health <= 0
            // keeps the engine LifecycleSystem from treating a mirrored actor as a fresh death event and
            // preserves the deathProcessed-implies-isDead invariant on revival.
            Spark::NativeDiagnostics::WorldSetHealth(world, entityId, health, maxHealth, health <= 0.0f);
        }
    } // namespace

    bool ARPGActorPresentation::Initialize(Spark::IEngineContext* context, const ARPGDemoEncounter* encounter,
                                           const ARPGMonsterSystem* monsters)
    {
        if (!encounter || !monsters)
        {
            return false;
        }
        m_context = context;
        m_encounter = encounter;
        m_monsters = monsters;
        SyncActors();
        if (m_heroEntity)
        {
            Spark::ModuleLog::Info(m_context, "ARPG actors: hero and {} monster(s) placed in the World",
                                   m_monsterEntities.size());
        }
        return true;
    }

    void ARPGActorPresentation::Shutdown()
    {
        DestroyActors();
        m_context = nullptr;
        m_encounter = nullptr;
        m_monsters = nullptr;
    }

    void ARPGActorPresentation::SyncActors()
    {
        if (!m_context || m_context->IsHeadless())
        {
            return;
        }
        ::World* world = m_context->GetWorld();
        if (world != m_ownedWorld)
        {
            m_heroEntity.reset();
            m_monsterEntities.clear();
            m_ownedWorld = world;
        }
        SyncHero();
        SyncMonsters();
    }

    void ARPGActorPresentation::SyncHero()
    {
        ::World* world = m_context ? m_context->GetWorld() : nullptr;
        const HeroData* hero = m_encounter ? m_encounter->GetHero() : nullptr;
        if (!world)
        {
            return;
        }
        if (!hero)
        {
            if (m_heroEntity && IsLive(*world, *m_heroEntity))
            {
                Spark::NativeDiagnostics::WorldDestroyEntity(*world, *m_heroEntity);
            }
            m_heroEntity.reset();
            return;
        }

        const uint32_t entityId = EnsureActor(*world, m_heroEntity, HeroEntityName, HERO_TINT, 0.12f);
        const float heroPos[3] = {0.0f, 0.0f, 0.0f};
        ApplyPose(*world, entityId, heroPos, HERO_YAW_DEGREES, 1.0f);
        ApplyHealth(*world, entityId, hero->health, hero->maxHealth);
    }

    void ARPGActorPresentation::SyncMonsters()
    {
        ::World* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world || !m_monsters)
        {
            return;
        }

        // Retire actors whose monster was killed and removed, cleared by a restart or replaced by a restore.
        for (auto it = m_monsterEntities.begin(); it != m_monsterEntities.end();)
        {
            if (m_monsters->GetMonster(it->first))
            {
                ++it;
                continue;
            }
            if (IsLive(*world, it->second))
            {
                Spark::NativeDiagnostics::WorldDestroyEntity(*world, it->second);
            }
            it = m_monsterEntities.erase(it);
        }

        const std::vector<MonsterData>& active = m_monsters->GetActiveMonsters();
        size_t arenaCount = 0;
        for (const MonsterData& monster : active)
        {
            arenaCount += HoldsArena(monster.rank) ? 1 : 0;
        }
        const size_t aisleCount = active.size() - arenaCount;

        size_t arenaIndex = 0;
        size_t aisleIndex = 0;
        for (const MonsterData& monster : active)
        {
            std::optional<uint32_t> cached;
            if (const auto found = m_monsterEntities.find(monster.monsterId); found != m_monsterEntities.end())
            {
                cached = found->second;
            }
            // The entity name is only built when the actor is (re)created, keeping steady-state syncs allocation-free.
            std::string name;
            if (!cached || !IsLive(*world, *cached))
            {
                name = MonsterEntityPrefix + monster.name;
            }
            float tint[4]{};
            float emissive = 0.0f;
            TintForRank(monster.rank, tint, emissive);
            const uint32_t entityId = EnsureActor(*world, cached, name, tint, emissive);
            m_monsterEntities[monster.monsterId] = *cached;

            float position[3]{0.0f, 0.0f, 0.0f};
            if (HoldsArena(monster.rank))
            {
                position[0] = RowOffset(arenaIndex++, arenaCount, ARENA_SPACING);
                position[2] = ARENA_Z;
            }
            else
            {
                position[0] = RowOffset(aisleIndex++, aisleCount, AISLE_SPACING);
                position[2] = AISLE_Z;
            }
            ApplyPose(*world, entityId, position, MONSTER_YAW_DEGREES, ScaleForRank(monster.rank));
            ApplyHealth(*world, entityId, monster.health, monster.maxHealth);
        }
    }

    void ARPGActorPresentation::RebuildAfterWorldLoad()
    {
        // The cached identifiers belong to the replaced World; never destroy through them.
        m_heroEntity.reset();
        m_monsterEntities.clear();

        ::World* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_ownedWorld && !m_context->IsHeadless())
        {
            for (const uint32_t entityId :
                 Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(*world, HeroEntityName))
            {
                if (Spark::NativeDiagnostics::WorldGetEntityName(*world, entityId) == HeroEntityName)
                {
                    Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
                }
            }
            for (const uint32_t entityId :
                 Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(*world, MonsterEntityPrefix))
            {
                Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
            }
        }
        SyncActors();
    }

    void ARPGActorPresentation::DestroyActors()
    {
        ::World* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_ownedWorld)
        {
            if (m_heroEntity && IsLive(*world, *m_heroEntity))
            {
                Spark::NativeDiagnostics::WorldDestroyEntity(*world, *m_heroEntity);
            }
            for (const auto& [monsterId, entityId] : m_monsterEntities)
            {
                if (IsLive(*world, entityId))
                {
                    Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
                }
            }
        }
        m_heroEntity.reset();
        m_monsterEntities.clear();
        m_ownedWorld = nullptr;
    }

    std::optional<uint32_t> ARPGActorPresentation::GetHeroEntity() const
    {
        return m_heroEntity;
    }

    std::optional<uint32_t> ARPGActorPresentation::GetMonsterEntity(uint32_t monsterId) const
    {
        const auto found = m_monsterEntities.find(monsterId);
        if (found == m_monsterEntities.end())
        {
            return std::nullopt;
        }
        return found->second;
    }

} // namespace ARPG
