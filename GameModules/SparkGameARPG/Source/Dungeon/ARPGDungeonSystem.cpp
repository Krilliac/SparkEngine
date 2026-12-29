/**
 * @file ARPGDungeonSystem.cpp
 * @brief Procedural dungeon floor generation and tier difficulty scaling
 */

#include "ARPGDungeonSystem.h"
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#if defined(SPARK_HAS_IMGUI) && !__has_include(<imgui.h>)
#undef SPARK_HAS_IMGUI
#endif
#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <random>
#include <sstream>
#include <string_view>

namespace ARPG
{

    static std::mt19937& GetDungeonRNG()
    {
        static thread_local std::mt19937 rng{std::random_device{}()};
        return rng;
    }

    bool ARPGDungeonSystem::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;
        RegisterTierConfigs();
        PlaceCryptKit();

        Spark::ModuleLog::Info(m_context, "ARPG dungeon system initialized with {} tiers", m_tierConfigs.size());
        Spark::ModuleLog::Info(
            m_context, "{}", "[ARPG] Dungeon system initialized (" + std::to_string(m_tierConfigs.size()) + " tiers)");
        return true;
    }

    void ARPGDungeonSystem::Shutdown()
    {
        RemoveCryptKit();
        m_floors.clear();
        m_currentFloorIndex = -1;
    }

    // =========================================================================
    // Crypt kit — Blender-authored props (tools/blender/author_arpg_kit.py)
    // =========================================================================

    void ARPGDungeonSystem::PlaceCryptKit()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world || (m_context && m_context->IsHeadless()))
        {
            return;
        }

        m_ownedWorld = world;

        // Meters, pivot at the ground-contact centre, front facing +Z (source Art/Blender/SparkGameARPG/arpg_kit.blend).
        // The hero starts at the origin looking down -Z: urns (the art for the "arpg_urn" fracture pattern registered
        // by ARPGEngineSystems) flank the approach, a spike trap guards the aisle, the boss hoard waits beside the far
        // wall and the portal gate that descends to the next floor closes the room, facing back toward the hero. They
        // are set dressing only: no collider, trigger or destructible component is attached. The OBJ/MTL base colours
        // render without a material.
        // The ModuleKits ARPG landmarks (Tools/model_pipeline/generate_starter_models.py, same conventions) frame the
        // boss arena: necrotic pillars flank it, ritual braziers light the portal gate and the arcane chest sits
        // beside the hoard. ARPGActorPresentation stands the boss between the pillars at z = -10.5.
        struct KitProp
        {
            const char* name;
            const char* meshPath;
            float position[3];
            float yawDegrees;
            float tint[4];
            float emissive;
        };
        static constexpr KitProp kit[] = {
            {"Crypt_Urn_West",
             "Assets/Models/ARPG/Kit/destructible_urn.obj",
             {-4.0f, 0.0f, -3.0f},
             20.0f,
             {0.76f, 0.44f, 0.28f, 1.0f},
             0.0f},
            {"Crypt_Urn_East",
             "Assets/Models/ARPG/Kit/destructible_urn.obj",
             {4.0f, 0.0f, -3.5f},
             -35.0f,
             {0.76f, 0.44f, 0.28f, 1.0f},
             0.0f},
            {"Crypt_Urn_Alcove",
             "Assets/Models/ARPG/Kit/destructible_urn.obj",
             {-4.6f, 0.0f, -10.0f},
             75.0f,
             {0.76f, 0.44f, 0.28f, 1.0f},
             0.0f},
            {"Crypt_SpikeTrap",
             "Assets/Models/ARPG/Kit/spike_trap.obj",
             {0.0f, 0.0f, -7.0f},
             0.0f,
             {0.55f, 0.58f, 0.64f, 1.0f},
             0.0f},
            {"Crypt_LootPile",
             "Assets/Models/ARPG/Kit/loot_pile.obj",
             {3.5f, 0.0f, -11.0f},
             -30.0f,
             {0.98f, 0.78f, 0.22f, 1.0f},
             0.25f},
            {"Crypt_PortalGate",
             "Assets/Models/ARPG/Kit/portal_gate.obj",
             {0.0f, 0.0f, -14.0f},
             0.0f,
             {0.35f, 0.78f, 1.0f, 1.0f},
             1.35f},
            {"Crypt_Pillar_West",
             "Assets/Models/ModuleKits/ARPG/necrotic_combat_pillar.obj",
             {-2.5f, 0.0f, -9.0f},
             0.0f,
             {0.42f, 0.36f, 0.52f, 1.0f},
             0.0f},
            {"Crypt_Pillar_East",
             "Assets/Models/ModuleKits/ARPG/necrotic_combat_pillar.obj",
             {2.5f, 0.0f, -9.0f},
             0.0f,
             {0.42f, 0.36f, 0.52f, 1.0f},
             0.0f},
            {"Crypt_Brazier_West",
             "Assets/Models/ModuleKits/ARPG/summoner_ritual_brazier.obj",
             {-3.2f, 0.0f, -13.0f},
             0.0f,
             {1.0f, 0.56f, 0.18f, 1.0f},
             1.15f},
            {"Crypt_Brazier_East",
             "Assets/Models/ModuleKits/ARPG/summoner_ritual_brazier.obj",
             {3.2f, 0.0f, -13.0f},
             0.0f,
             {1.0f, 0.56f, 0.18f, 1.0f},
             1.15f},
            {"Crypt_ArcaneChest",
             "Assets/Models/ModuleKits/ARPG/arcane_loot_chest.obj",
             {5.0f, 0.0f, -12.6f},
             -60.0f,
             {0.62f, 0.46f, 0.96f, 1.0f},
             0.35f},
        };
        for (const KitProp& prop : kit)
        {
            const uint32_t entityId = Spark::NativeDiagnostics::WorldCreateEntity(*world, prop.name);
            const float rot[3] = {0.0f, prop.yawDegrees, 0.0f};
            const float scale[3] = {1.0f, 1.0f, 1.0f};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entityId, prop.position, rot, scale);
            Spark::NativeDiagnostics::WorldSetMesh(*world, entityId, prop.meshPath, prop.emissive, true);
            Spark::NativeDiagnostics::WorldSetMeshTint(*world, entityId, prop.tint[0], prop.tint[1], prop.tint[2],
                                                       prop.tint[3]);
            m_kitEntities.push_back(entityId);
        }
        Spark::ModuleLog::Info(m_context, "ARPG crypt: placed {} kit props (ARPG Kit and ModuleKits/ARPG)",
                               m_kitEntities.size());
        Spark::ModuleLog::Info(m_context, "{}",
                               "[ARPG] Crypt: placed " + std::to_string(m_kitEntities.size()) +
                                   " kit props (ARPG Kit and ModuleKits/ARPG)");
    }

    void ARPGDungeonSystem::RemoveCryptKit()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (world && world == m_ownedWorld)
        {
            for (uint32_t entityId : m_kitEntities)
            {
                if (Spark::NativeDiagnostics::WorldIsEntityValid(*world, entityId))
                {
                    Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
                }
            }
        }
        m_kitEntities.clear();
        m_ownedWorld = nullptr;
    }

    void ARPGDungeonSystem::RebuildCryptKitAfterWorldLoad()
    {
        // SaveSystem gave the restored entities fresh identifiers, so the cached ones may name unrelated entities:
        // drop them unused, remove every restored kit prop (it may come from an older kit layout) and place anew.
        m_kitEntities.clear();
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world || (m_context && m_context->IsHeadless()))
        {
            return;
        }

        if (world != m_ownedWorld)
        {
            m_ownedWorld = nullptr;
            PlaceCryptKit();
            return;
        }
        const std::vector<uint32_t> restoredProps =
            Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(*world, CRYPT_PROP_PREFIX);
        for (const uint32_t entityId : restoredProps)
        {
            Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
        }
        PlaceCryptKit();
    }

    // Intentional: deltaTime reserved for future dungeon event timers
    void ARPGDungeonSystem::Update([[maybe_unused]] float deltaTime)
    {
        // Future: dungeon event timers, trap triggers, ambient spawning
    }

    void ARPGDungeonSystem::RegisterTierConfigs()
    {
        m_tierConfigs.clear();

        DungeonTierConfig normal;
        normal.tier = ARPGDungeonTier::Normal;
        normal.name = "Normal";
        normal.hpMultiplier = 1.0f;
        normal.damageMultiplier = 1.0f;
        normal.xpMultiplier = 1.0f;
        normal.lootBonusChance = 0.0f;
        normal.minMonsterLevel = 1;
        normal.maxMonsterLevel = 30;
        m_tierConfigs.push_back(normal);

        DungeonTierConfig nightmare;
        nightmare.tier = ARPGDungeonTier::Nightmare;
        nightmare.name = "Nightmare";
        nightmare.hpMultiplier = 2.0f;
        nightmare.damageMultiplier = 1.8f;
        nightmare.xpMultiplier = 2.0f;
        nightmare.lootBonusChance = 10.0f;
        nightmare.minMonsterLevel = 25;
        nightmare.maxMonsterLevel = 50;
        m_tierConfigs.push_back(nightmare);

        DungeonTierConfig hell;
        hell.tier = ARPGDungeonTier::Hell;
        hell.name = "Hell";
        hell.hpMultiplier = 4.0f;
        hell.damageMultiplier = 3.5f;
        hell.xpMultiplier = 3.0f;
        hell.lootBonusChance = 25.0f;
        hell.minMonsterLevel = 45;
        hell.maxMonsterLevel = 65;
        m_tierConfigs.push_back(hell);

        DungeonTierConfig inferno;
        inferno.tier = ARPGDungeonTier::Inferno;
        inferno.name = "Inferno";
        inferno.hpMultiplier = 8.0f;
        inferno.damageMultiplier = 6.0f;
        inferno.xpMultiplier = 5.0f;
        inferno.lootBonusChance = 50.0f;
        inferno.minMonsterLevel = 60;
        inferno.maxMonsterLevel = 70;
        m_tierConfigs.push_back(inferno);
    }

    const DungeonTierConfig* ARPGDungeonSystem::GetTierConfig(ARPGDungeonTier tier) const
    {
        for (const auto& config : m_tierConfigs)
        {
            if (config.tier == tier)
            {
                return &config;
            }
        }
        return nullptr;
    }

    DungeonLevel ARPGDungeonSystem::GenerateFloor(ARPGDungeonTier tier, int floorNumber)
    {
        const auto* tierConfig = GetTierConfig(tier);

        DungeonLevel level;
        level.tier = tier;
        level.floorNumber = floorNumber;

        // Deterministic seed from tier + floor for reproducible layouts
        level.layoutSeed = static_cast<uint32_t>(tier) * 10000 + static_cast<uint32_t>(floorNumber);

        // Monster density increases with depth
        level.monsterDensity = 1.0f + static_cast<float>(floorNumber) * 0.1f;

        // Elite pack chance increases with floor depth
        float eliteChance = BASE_ELITE_CHANCE + ELITE_CHANCE_PER_FLOOR * static_cast<float>(floorNumber);
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        level.hasElitePack = (dist(GetDungeonRNG()) < eliteChance);

        // Boss every BOSS_FLOOR_INTERVAL floors
        level.hasBoss = (floorNumber > 0 && floorNumber % BOSS_FLOOR_INTERVAL == 0);

        // Monster level scales with floor and tier
        if (tierConfig)
        {
            int levelRange = tierConfig->maxMonsterLevel - tierConfig->minMonsterLevel;
            float floorProgress = static_cast<float>(floorNumber) / 20.0f; // ~20 floors per tier
            floorProgress = std::min(floorProgress, 1.0f);
            level.monsterLevel =
                tierConfig->minMonsterLevel + static_cast<int>(static_cast<float>(levelRange) * floorProgress);
        }
        else
        {
            level.monsterLevel = floorNumber;
        }

        return level;
    }

    const DungeonLevel* ARPGDungeonSystem::GetCurrentFloor() const
    {
        if (m_currentFloorIndex < 0 || m_currentFloorIndex >= static_cast<int>(m_floors.size()))
        {
            return nullptr;
        }
        return &m_floors[static_cast<size_t>(m_currentFloorIndex)];
    }

    int ARPGDungeonSystem::GetCurrentFloorNumber() const
    {
        const auto* floor = GetCurrentFloor();
        return floor ? floor->floorNumber : 0;
    }

    void ARPGDungeonSystem::SetDungeonTier(ARPGDungeonTier tier)
    {
        m_currentTier = tier;
        m_floors.clear();
        m_currentFloorIndex = -1;

        const auto* config = GetTierConfig(tier);
        std::string tierName = config ? config->name : "Unknown";
        Spark::ModuleLog::Info(m_context, "ARPG dungeon tier set to: {}", tierName.c_str());
        Spark::ModuleLog::Info(m_context, "{}", "[ARPG] Dungeon tier set to: " + tierName);
    }

    void ARPGDungeonSystem::DescendToNextFloor()
    {
        int nextFloor = (m_currentFloorIndex >= 0) ? GetCurrentFloorNumber() + 1 : 1;
        DungeonLevel level = GenerateFloor(m_currentTier, nextFloor);
        m_floors.push_back(level);
        m_currentFloorIndex = static_cast<int>(m_floors.size()) - 1;

        std::string msg = "[ARPG] Descended to floor " + std::to_string(nextFloor);
        msg += " (MonLv:" + std::to_string(level.monsterLevel);
        msg += " Density:" + std::to_string(static_cast<int>(level.monsterDensity * 100.0f)) + "%";
        if (level.hasElitePack)
        {
            msg += " ELITE";
        }
        if (level.hasBoss)
        {
            msg += " BOSS";
        }
        msg += ")";
        Spark::ModuleLog::Info(m_context, "ARPG descended to floor {} (monster level {})", nextFloor,
                               level.monsterLevel);
        Spark::ModuleLog::Info(m_context, "{}", msg);
    }

    std::string ARPGDungeonSystem::GetDungeonStatusString() const
    {
        std::ostringstream ss;
        ss << "=== ARPG Dungeon System ===\n";

        ss << "Difficulty tiers:\n";
        for (const auto& config : m_tierConfigs)
        {
            ss << "  " << config.name << " - HP x" << config.hpMultiplier << " DMG x" << config.damageMultiplier
               << " XP x" << config.xpMultiplier << " Lv" << config.minMonsterLevel << "-" << config.maxMonsterLevel
               << "\n";
        }

        const auto* floor = GetCurrentFloor();
        if (floor)
        {
            ss << "\nCurrent: Floor " << floor->floorNumber << " | MonLv:" << floor->monsterLevel
               << " | Density:" << static_cast<int>(floor->monsterDensity * 100.0f) << "%";
            if (floor->hasElitePack)
            {
                ss << " | ELITE PACK";
            }
            if (floor->hasBoss)
            {
                ss << " | BOSS";
            }
            ss << "\n";
        }
        else
        {
            ss << "\nNot currently in a dungeon\n";
        }

        ss << "Total floors explored: " << m_floors.size() << "\n";
        return ss.str();
    }

    void ARPGDungeonSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (ImGui::TreeNode("ARPG Dungeon System"))
        {
            ImGui::Text("Tiers: %zu | Floors explored: %zu", m_tierConfigs.size(), m_floors.size());

            const auto* floor = GetCurrentFloor();
            if (floor)
            {
                ImGui::Text("Current: Floor %d | MonLv %d | Density %.0f%%", floor->floorNumber, floor->monsterLevel,
                            floor->monsterDensity * 100.0f);
                if (floor->hasElitePack)
                {
                    ImGui::TextColored({1, 0.5f, 0, 1}, "ELITE PACK present");
                }
                if (floor->hasBoss)
                {
                    ImGui::TextColored({1, 0, 0, 1}, "BOSS present");
                }
            }
            else
            {
                ImGui::Text("Not in dungeon");
            }
            ImGui::TreePop();
        }
#endif
    }

} // namespace ARPG
