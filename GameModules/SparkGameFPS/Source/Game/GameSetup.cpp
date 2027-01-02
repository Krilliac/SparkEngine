/**
 * @file GameSetup.cpp
 * @brief Game initialization helpers — scene creation, system setup
 *
 * Extracted from Game.cpp to keep init/setup logic separate from
 * the per-frame game loop and rendering.
 */

#include <Spark/NativeTypes.h>
#include "Core/FPSLog.h"
#ifdef SPARK_PLATFORM_WINDOWS
#include <windows.h>
#endif // SPARK_PLATFORM_WINDOWS
#include <cstdint>

#include "Game.h"
#include <Spark/SceneManager.h>
#include <Spark/SparkEngineCamera.h>
#include "ClassSystem.h"
#include "Enemy.h"
#include "WaveSpawner.h"
#include "ProgressionSystem.h"
#include "LootSystem.h"

#include <Spark/CubeObject.h>
#include <Spark/PlaneObject.h>
#include <Spark/SphereObject.h>
#include <Spark/WallObject.h>
#include "ModelObject.h"
#include "Player.h"
#include <Spark/EventSystem.h>


#include <algorithm>
#include <charconv>

using namespace DirectX;

/*-------------------------------------------------------------
  Extracted init helpers — called from Game::Initialize()
--------------------------------------------------------------*/

void Game::InitializeInteractionObjects()
{
    FPS_LOG_INFO("Initializing interaction objects and damage zones");
    m_interactionSystem = std::make_unique<Spark::InteractionSystem>();
    m_interactionSystem->Initialize();
    m_player->SetInteractionSystem(m_interactionSystem.get());

    // NOTE: Interactive objects and damage zones are now defined in the scene file
    // (Assets/Scenes/level1.scene) as [Interaction] and [TriggerVolume] entries.
    // They can be placed and edited in the SparkEditor without recompiling.
    // The code below shows the equivalent C++ approach for reference.

    // --- Code-based approach (kept for reference; scene file is now primary) ---
    // auto* dev = NativeRenderer().GetDevice();
    // auto* ctx = NativeRenderer().GetContext();
    //
    // // Doors
    // auto* door1 = m_interactionSystem->SpawnDoor({10.0f, 1.5f, 0.0f}, {0.2f, 3.0f, 2.0f}, dev, ctx);
    // if (door1) door1->SetSlideDirection({0, 1, 0});
    // m_interactionSystem->SpawnDoor({-10.0f, 1.5f, 5.0f}, {0.2f, 3.0f, 2.0f}, dev, ctx);
    //
    // // Class change terminals
    // m_interactionSystem->SpawnClassTerminal({0.0f, 0.5f, -15.0f}, m_classSystem.get(), dev, ctx);
    // m_interactionSystem->SpawnClassTerminal({15.0f, 0.5f, 15.0f}, m_classSystem.get(), dev, ctx);
    //
    // // Pickups
    // m_interactionSystem->SpawnPickup(SparkEditor::InteractiveObjectType::HEALTH_PICKUP,
    //                                  {5.0f, 0.5f, 10.0f}, 50.0f, dev, ctx);
    // m_interactionSystem->SpawnPickup(SparkEditor::InteractiveObjectType::ARMOR_PICKUP,
    //                                  {-5.0f, 0.5f, 10.0f}, 50.0f, dev, ctx);
    // m_interactionSystem->SpawnPickup(SparkEditor::InteractiveObjectType::AMMO_PICKUP,
    //                                  {0.0f, 0.5f, 20.0f}, 60.0f, dev, ctx);
    // m_interactionSystem->SpawnPickup(SparkEditor::InteractiveObjectType::HEALTH_PICKUP,
    //                                  {-15.0f, 0.5f, -10.0f}, 25.0f, dev, ctx);
    //
    // // Jump pads
    // m_interactionSystem->SpawnJumpPad({12.0f, 0.1f, 12.0f}, 18.0f, dev, ctx);
    // m_interactionSystem->SpawnJumpPad({-12.0f, 0.1f, -12.0f}, 15.0f, dev, ctx);
    //
    // // Teleporter pair
    // m_interactionSystem->SpawnTeleporterPair({-20.0f, 0.5f, -20.0f}, {20.0f, 0.5f, 20.0f}, dev, ctx);
    //
    // // Elevator
    // m_interactionSystem->SpawnElevator({-8.0f, 0.0f, 0.0f}, {-8.0f, 12.0f, 0.0f}, dev, ctx);
    //
    // // Destructible barrels
    // m_interactionSystem->SpawnDestructible({7.0f, 0.5f, -5.0f}, 50.0f, dev, ctx);
    // m_interactionSystem->SpawnDestructible({8.0f, 0.5f, -5.0f}, 50.0f, dev, ctx);
    // m_interactionSystem->SpawnDestructible({7.5f, 1.3f, -5.0f}, 30.0f, dev, ctx);

    FPS_CONSOLE("Interaction objects loaded from scene file", "SUCCESS");

    // Damage zone system still needs runtime initialization for callbacks
    m_damageZoneSystem = std::make_unique<Spark::DamageZoneSystem>();
    m_damageZoneSystem->Initialize();

    // NOTE: Damage zones are now defined in the scene file as [TriggerVolume] entries.
    // The code below shows the equivalent C++ approach for reference.
    // m_damageZoneSystem->CreateLavaZone("Arena_Lava_Pit", {0.0f, -2.0f, 0.0f}, {3.0f, 2.0f, 3.0f});
    // m_damageZoneSystem->CreateVoidZone("Arena_Boundary", {0.0f, -20.0f, 0.0f}, {100.0f, 5.0f, 100.0f});
    // m_damageZoneSystem->CreateElectricZone("Electric_Trap", {15.0f, 0.5f, -15.0f}, {3.0f, 2.0f, 3.0f});

    FPS_CONSOLE("Damage zones loaded from scene file", "SUCCESS");
}

void Game::InitializeRespawnAndVehicles()
{
    // scene_load re-enters here through RefreshAuthoredSceneRuntimeState. The
    // respawn system owns live match state (score, kill history, and a pending
    // death with its countdown), so it is created once and only its spawn table
    // is rebound. Recreating it dropped a pending death, leaving a player who
    // died before scene_load dead forever, and zeroed the scoreboard.
    if (!m_respawnSystem)
    {
        m_respawnSystem = std::make_unique<Spark::RespawnSystem>();
        m_respawnSystem->Initialize();
    }
    m_respawnSystem->SetEventBus(m_eventBus);

    // Close the death -> respawn -> score loop: without this callback a death
    // only deactivates the player and the single-player slice ends there.
    if (m_player)
    {
        m_player->SetDeathCallback(
            [this]()
            {
                if (m_respawnSystem)
                {
                    m_respawnSystem->OnPlayerDeath("Enemy", "Unknown", false);
                }
                if (m_gameMode)
                {
                    m_gameMode->RecordKill("Enemy", "Player1");
                }
            });
    }

    // BindSpawnPoints keeps the built-in fallback when no valid authored point
    // exists, so absent/invalid scenes still remain playable.
    std::vector<Spark::RespawnPoint> authoredSpawns;
    if (m_sceneManager)
    {
        authoredSpawns = Spark::RespawnSystem::CollectAuthoredSpawnPoints(*m_sceneManager);
    }
    const int authoredRespawns = m_respawnSystem->BindSpawnPoints(authoredSpawns);
    const Spark::RespawnPoint preferred = m_respawnSystem->GetBestSpawnPoint(-1);
    FPS_CONSOLE("Scene-authored respawn points: " + std::to_string(authoredRespawns) + "; preferred at (" +
                    std::to_string(preferred.position.x) + ", " + std::to_string(preferred.position.y) + ", " +
                    std::to_string(preferred.position.z) + ")",
                "SUCCESS");

    // NOTE: Vehicles are now defined in the scene file as [Vehicle] entries.
    // The code below shows the equivalent C++ approach for reference.
    //
    // auto* dev = NativeRenderer().GetDevice();
    // auto* ctx = NativeRenderer().GetContext();
    // m_vehicleSystem->SpawnVehicle(SparkEditor::VehicleType::BUGGY, {25.0f, 0.5f, 0.0f}, dev, ctx);
    // m_vehicleSystem->SpawnVehicle(SparkEditor::VehicleType::MOTORCYCLE, {-25.0f, 0.5f, 0.0f}, dev, ctx);
    // m_vehicleSystem->SpawnVehicle(SparkEditor::VehicleType::TANK, {0.0f, 0.5f, 25.0f}, dev, ctx);
    // m_vehicleSystem->SpawnVehicle(SparkEditor::VehicleType::HELICOPTER, {0.0f, 5.0f, -25.0f}, dev, ctx);

    FPS_CONSOLE("Vehicles loaded from scene file", "SUCCESS");
}

void Game::InitializeGameModeAndHUD()
{
    FPS_LOG_INFO("Initializing game mode and HUD systems");
    m_gameMode = std::make_unique<Spark::GameMode>();
    Spark::GameModeRules rules = Spark::GameMode::GetPreset(Spark::GameModeType::Deathmatch);
    m_gameMode->Initialize(rules);
    m_gameMode->AddPlayer("Player1");
    m_gameMode->StartMatch();
    FPS_CONSOLE("GameMode initialized (Deathmatch)", "SUCCESS");

    m_hudSystem = std::make_unique<Spark::HUDSystem>();
    m_hudSystem->Initialize();
    m_hudSystem->SetPlayer(m_player.get());
    m_hudSystem->SetCurrentClass(GetPlayerClass());
    FPS_CONSOLE("HUD system initialized", "SUCCESS");

    if (m_player)
    {
        m_player->SetDamageCallback(
            [this](float appliedDamage, const DirectX::XMFLOAT3& sourcePos, bool hasSource)
            {
                if (!m_hudSystem || !m_player)
                {
                    return;
                }
                const float maxRef = std::max(1.0f, m_player->GetMaxHealth());
                const float intensity = std::clamp(appliedDamage / maxRef, 0.12f, 1.0f);
                m_hudSystem->TriggerDamageFlash(intensity);
                if (hasSource)
                {
                    m_hudSystem->AddDamageFromWorldPos(sourcePos, m_player->GetPosition(),
                                                       m_player->GetForwardDirection(), intensity);
                }
                else
                {
                    m_hudSystem->AddDamageIndicator(0.0f, intensity);
                }
            });

        m_player->SetWeaponSwitchCallback(
            [this](WeaponType type, int slotIndex)
            {
                if (m_hudSystem)
                {
                    m_hudSystem->ShowWeaponSwitch(WeaponTypeToString(type), slotIndex + 1);
                }
            });

        m_player->SetAbilityActivatedCallback(
            [this](SparkEditor::ClassAbility ability, bool isPrimary)
            {
                if (m_hudSystem)
                {
                    m_hudSystem->ShowAbilityActivation(Spark::ClassSystem::GetAbilityName(ability), isPrimary);
                }
            });
    }

    // Wire GameMode event callbacks to HUD system
    auto& events = m_gameMode->GetEvents();

    events.onPlayerKill = [this](const std::string&)
    {
        if (m_hudSystem && !m_hudSystem->IsHitMarkerVisible())
        {
            m_hudSystem->ShowKillHitMarker(false);
        }
    };

    events.onPlayerDeath = [this](const std::string&)
    {
        if (m_hudSystem)
        {
            m_hudSystem->AddDamageIndicator(0.0f, 1.0f, 2.0f);
        }
    };

    events.onRoundStart = [this](int roundNum)
    {
        std::string msg = "Round " + std::to_string(roundNum) + " started";
        FPS_CONSOLE(msg, "INFO");
    };

    events.onRoundEnd = [this](const Spark::RoundResult& result)
    {
        std::string msg = "Round " + std::to_string(result.roundNumber) +
                          " ended - MVP: " + std::string(result.mvpPlayer.begin(), result.mvpPlayer.end());
        FPS_CONSOLE(msg, "INFO");
    };

    events.onMatchEnd = [this](Spark::Team winner)
    {
        const char* teamName = (winner == Spark::Team::Alpha)   ? "Alpha"
                               : (winner == Spark::Team::Bravo) ? "Bravo"
                                                                : "None";
        std::string tn(teamName);
        std::string msg = "Match ended - Winner: " + std::string(tn.begin(), tn.end());
        FPS_CONSOLE(msg, "INFO");
    };

    events.onKillStreak = [this](const std::string& player, int streak)
    {
        if (m_hudSystem)
        {
            std::string streakMsg = player + " is on a " + std::to_string(streak) + " kill streak!";
            m_hudSystem->AddKillFeedEntry("", player, streakMsg);
        }
    };

    events.onFirstBlood = [this](const std::string& player)
    {
        if (m_hudSystem)
        {
            m_hudSystem->AddKillFeedEntry(player, "", "First Blood");
        }
    };

    events.onScoreUpdate = [this](Spark::Team, int)
    {
        if (m_hudSystem && m_gameMode)
        {
            auto scores = m_gameMode->GetScoreboard();
            std::vector<Spark::ScoreboardEntry> entries;
            entries.reserve(scores.size());
            for (const auto& ps : scores)
            {
                Spark::ScoreboardEntry entry;
                entry.playerName = ps.playerName;
                entry.kills = ps.kills;
                entry.deaths = ps.deaths;
                entry.assists = ps.assists;
                entry.score = ps.totalScore;
                entry.isLocalPlayer = (ps.playerName == "Player1");
                entries.push_back(std::move(entry));
            }
            m_hudSystem->SetScoreboard(entries);
        }
    };

    FPS_CONSOLE("GameMode events wired to HUD", "SUCCESS");
}

void Game::InitializeInventorySystem()
{
    FPS_LOG_INFO("Initializing inventory system with item registry");
    Spark::ItemDef healthPotion;
    healthPotion.id = 1;
    healthPotion.name = "Health Potion";
    healthPotion.description = "Restores 50 HP";
    healthPotion.category = Spark::ItemCategory::Consumable;
    healthPotion.rarity = Spark::ItemRarity::Common;
    healthPotion.maxStackSize = 10;
    healthPotion.weight = 0.5f;
    m_itemRegistry.RegisterItem(healthPotion);

    Spark::ItemDef armorShard;
    armorShard.id = 2;
    armorShard.name = "Armor Shard";
    armorShard.description = "Adds 25 armor";
    armorShard.category = Spark::ItemCategory::Consumable;
    armorShard.rarity = Spark::ItemRarity::Common;
    armorShard.maxStackSize = 5;
    armorShard.weight = 0.3f;
    m_itemRegistry.RegisterItem(armorShard);

    Spark::ItemDef ammoPack;
    ammoPack.id = 3;
    ammoPack.name = "Ammo Pack";
    ammoPack.description = "Standard ammunition";
    ammoPack.category = Spark::ItemCategory::Material;
    ammoPack.rarity = Spark::ItemRarity::Common;
    ammoPack.maxStackSize = 20;
    ammoPack.weight = 0.2f;
    m_itemRegistry.RegisterItem(ammoPack);

    Spark::ItemDef rareWeapon;
    rareWeapon.id = 4;
    rareWeapon.name = "Plasma Rifle";
    rareWeapon.description = "High-energy plasma weapon";
    rareWeapon.category = Spark::ItemCategory::Weapon;
    rareWeapon.rarity = Spark::ItemRarity::Rare;
    rareWeapon.maxStackSize = 1;
    rareWeapon.weight = 5.0f;
    m_itemRegistry.RegisterItem(rareWeapon);

    m_playerInventory.maxSlots = 20;
    m_playerInventory.maxWeight = 50.0f;
    FPS_CONSOLE("Inventory system initialized (4 item types)", "SUCCESS");
}

void Game::InitializeQuestSystem()
{
    Spark::QuestDef arenaQuest;
    arenaQuest.id = 1;
    arenaQuest.name = "Arena Champion";
    arenaQuest.description = "Prove your worth in the combat arena";
    arenaQuest.objectives.push_back({Spark::ObjectiveType::Kill, "Defeat 10 enemies", 0, 10});
    arenaQuest.objectives.push_back({Spark::ObjectiveType::Survive, "Survive for 120 seconds", 0, 1});
    arenaQuest.reward.experiencePoints = 500;
    m_questRegistry.RegisterQuest(arenaQuest);

    Spark::QuestDef exploreQuest;
    exploreQuest.id = 2;
    exploreQuest.name = "Explorer";
    exploreQuest.description = "Discover all gravity zones";
    exploreQuest.objectives.push_back({Spark::ObjectiveType::Reach, "Visit low-gravity zone", 0, 1});
    exploreQuest.objectives.push_back({Spark::ObjectiveType::Reach, "Visit zero-gravity zone", 0, 1});
    exploreQuest.objectives.push_back({Spark::ObjectiveType::Reach, "Visit reverse-gravity zone", 0, 1});
    exploreQuest.reward.experiencePoints = 300;
    m_questRegistry.RegisterQuest(exploreQuest);

    Spark::QuestDef collectQuest;
    collectQuest.id = 3;
    collectQuest.name = "Scavenger";
    collectQuest.description = "Collect supplies from the arena";
    collectQuest.objectives.push_back({Spark::ObjectiveType::Collect, "Collect 5 health potions", 1, 5});
    collectQuest.objectives.push_back({Spark::ObjectiveType::Collect, "Collect 3 ammo packs", 3, 3});
    collectQuest.reward.experiencePoints = 200;
    collectQuest.reward.currency = 100;
    m_questRegistry.RegisterQuest(collectQuest);

    // Auto-start the first quest
    Spark::QuestOps::StartQuest(m_playerQuests, m_questRegistry, 1);
    FPS_CONSOLE("Quest system initialized (3 quests, 1 active)", "SUCCESS");
}

/*-------------------------------------------------------------
  Enemy spawning and management
--------------------------------------------------------------*/

Enemy* Game::SpawnEnemy(EnemyType type, float x, float y, float z)
{
    auto* dev = NativeRenderer().GetDevice();
    auto* ctx = NativeRenderer().GetContext();

    auto enemy = std::make_unique<Enemy>();
    HRESULT hr = enemy->Initialize(dev, ctx, type, m_player.get());
    if (FAILED(hr))
    {
        FPS_LOG_ERROR("Failed to initialize enemy at ({:.1f}, {:.1f}, {:.1f})", x, y, z);
        return nullptr;
    }

    enemy->SetPosition({x, y, z});
    enemy->SetName("Enemy_" + std::to_string(enemy->GetID()));
    enemy->SetAllies(&m_enemies);

    Enemy* ptr = enemy.get();
    m_enemies.push_back(ptr);
    m_gameObjects.push_back(std::move(enemy));
    return ptr;
}

size_t Game::GetAliveEnemyCount() const
{
    size_t count = 0;
    for (const auto* e : m_enemies)
    {
        if (e && e->IsAlive())
        {
            ++count;
        }
    }
    return count;
}

void Game::InitializeEnemies()
{
    FPS_LOG_INFO("Spawning initial AI enemies for combat arena");
    // Spawn AI enemies with patrol routes for the combat arena.
    // Grunts patrol cardinal positions around the arena perimeter.
    auto* g1 = SpawnEnemy(EnemyType::Grunt, 15.0f, 1.0f, 15.0f);
    auto* g2 = SpawnEnemy(EnemyType::Grunt, -15.0f, 1.0f, 15.0f);
    auto* g3 = SpawnEnemy(EnemyType::Grunt, 15.0f, 1.0f, -15.0f);
    auto* g4 = SpawnEnemy(EnemyType::Grunt, -15.0f, 1.0f, -15.0f);

    if (g1)
    {
        g1->SetPatrolPoints({{15, 1, 15}, {15, 1, -5}, {5, 1, -5}});
    }
    if (g2)
    {
        g2->SetPatrolPoints({{-15, 1, 15}, {-15, 1, -5}, {-5, 1, -5}});
    }
    if (g3)
    {
        g3->SetPatrolPoints({{15, 1, -15}, {5, 1, -15}, {5, 1, -5}});
    }
    if (g4)
    {
        g4->SetPatrolPoints({{-15, 1, -15}, {-5, 1, -15}, {-5, 1, -5}});
    }

    // Scouts — fast flankers on the sides
    SpawnEnemy(EnemyType::Scout, 10.0f, 1.0f, 0.0f);
    SpawnEnemy(EnemyType::Scout, -10.0f, 1.0f, 0.0f);

    // Guard — stationary sentry watching the center
    SpawnEnemy(EnemyType::Guard, 0.0f, 1.0f, -10.0f);

    // Heavy — arena boss near the back
    SpawnEnemy(EnemyType::Heavy, 0.0f, 1.0f, 18.0f);

    // Snipers — long-range on elevated platforms
    SpawnEnemy(EnemyType::Sniper, 22.0f, 4.0f, 0.0f);
    SpawnEnemy(EnemyType::Sniper, -22.0f, 4.0f, 0.0f);

    // Medic — stays near the guard, heals allies
    SpawnEnemy(EnemyType::Medic, 2.0f, 1.0f, -8.0f);

    std::string msg = "AI enemies spawned: " + std::to_string(m_enemies.size()) +
                      " (4 grunts, 2 scouts, 1 guard, 1 heavy, 2 snipers, 1 medic)";
    FPS_CONSOLE(msg, "SUCCESS");
}

/*-------------------------------------------------------------
  Wave Spawner, Progression, and Loot Systems
--------------------------------------------------------------*/

void Game::InitializeGameplaySystems()
{
    FPS_LOG_INFO("Initializing gameplay systems (waves, progression, loot)");
    // --- Wave Spawner ---
    m_waveSpawner = std::make_unique<Spark::WaveSpawner>();

    std::vector<XMFLOAT3> enemySpawnPoints;
    if (m_sceneManager)
    {
        for (int i = 0; i < m_sceneManager->GetNodeCount(); ++i)
        {
            const SceneNode* node = m_sceneManager->GetNode(i);
            if (!node || node->type != "SpawnPoint")
            {
                continue;
            }
            const auto tag = node->properties.find("tag");
            if (tag != node->properties.end() && tag->second == "wave_spawn")
            {
                enemySpawnPoints.push_back(node->position);
            }
        }
    }
    m_waveSpawner->Initialize(enemySpawnPoints);

    // --- Progression ---
    m_progression = std::make_unique<Spark::ProgressionSystem>();
    m_progression->Initialize();
    FPS_LOG_INFO("Progression system initialized (level 1, max {})", m_progression->GetMaxLevel());
    FPS_CONSOLE("Progression system initialized (level 1, 50 max)", "SUCCESS");

    // Wire progression callbacks to HUD
    m_progression->GetCallbacks().onLevelUp = [this](int newLevel, const Spark::LevelBonuses& bonuses)
    {
        FPS_LOG_INFO("Level up! Now level {}", newLevel);
        std::string message = "LEVEL UP! Now level " + std::to_string(newLevel);
        FPS_CONSOLE(message, "SUCCESS");
        if (m_hudSystem)
        {
            m_hudSystem->AddKillFeedEntry("", "Player1", "LEVEL UP: " + std::to_string(newLevel));
        }

        // Apply level bonuses to player
        if (m_player)
        {
            m_player->Console_SetMaxHealth(100.0f + bonuses.healthBonus);
            m_player->Console_SetHealth(m_player->GetMaxHealth()); // Full heal on level up
        }
    };

    m_progression->GetCallbacks().onUnlock = [this](const Spark::LevelUnlock& unlock)
    {
        if (m_hudSystem)
        {
            m_hudSystem->AddKillFeedEntry("", "UNLOCK", unlock.name + " - " + unlock.description);
        }
    };

    m_progression->GetCallbacks().onXPAwarded = [](int base, const std::string& source, int modified)
    { FPS_LOG_DEBUG("XP awarded: {} (source: {}, modified: {})", base, source.c_str(), modified); };

    // --- Loot System ---
    m_lootSystem = std::make_unique<Spark::LootSystem>();
    m_lootSystem->Initialize();
    if (m_player)
    {
        m_player->SetLootSystem(m_lootSystem.get());
    }

    // Wire loot callbacks
    m_lootSystem->GetCallbacks().onPowerUpCollected = [this](Spark::PowerUpType type, float duration)
    {
        if (m_hudSystem)
        {
            std::string msg =
                std::string(Spark::LootSystem::GetPowerUpName(type)) + " (" + std::to_string((int)duration) + "s)";
            m_hudSystem->AddKillFeedEntry("", "POWER-UP", msg);
        }
    };

    // Wire wave callbacks
    m_waveSpawner->GetCallbacks().onWaveStart = [this](int waveNum, const std::string& announcement)
    {
        if (m_hudSystem)
        {
            m_hudSystem->AddKillFeedEntry("", "WAVE", announcement);
        }
        FPS_CONSOLE(std::string(announcement.begin(), announcement.end()) + " starting!", "INFO");
    };

    m_waveSpawner->GetCallbacks().onWaveComplete = [this](int waveNum, int killed)
    {
        // Award XP for wave clear
        if (m_progression)
        {
            m_progression->AwardXP(Spark::ProgressionSystem::XP_PER_WAVE_CLEAR, "wave_clear");
        }

        if (m_hudSystem)
        {
            std::string msg = "Wave " + std::to_string(waveNum) + " cleared! +" +
                              std::to_string(Spark::ProgressionSystem::XP_PER_WAVE_CLEAR) + " XP";
            m_hudSystem->AddKillFeedEntry("", "WAVE", msg);
        }
    };

    m_waveSpawner->GetCallbacks().onAllWavesComplete = [this](int totalWaves)
    {
        if (m_hudSystem)
        {
            m_hudSystem->AddKillFeedEntry("", "VICTORY", "All " + std::to_string(totalWaves) + " waves cleared!");
        }
        if (m_gameMode && m_gameMode->IsMatchActive())
        {
            m_gameMode->EndRound(Spark::Team::None);
        }
    };

    FPS_CONSOLE("Gameplay systems initialized (waves, progression, loot)", "SUCCESS");
}

bool Game::StartWaves()
{
    if (!m_waveSpawner || !m_gameMode)
    {
        FPS_CONSOLE("Wave mode unavailable - gameplay systems are not initialized", "ERROR");
        return false;
    }

    auto rules = Spark::GameMode::GetPreset(Spark::GameModeType::Survival);
    if (!m_gameMode->Initialize(rules))
    {
        FPS_CONSOLE("Wave mode unavailable - survival rules are invalid", "ERROR");
        return false;
    }

    m_gameMode->AddPlayer("Player1");
    m_gameMode->StartMatch();

    // A restart begins a clean encounter instead of carrying surviving actors
    // into the next wave-one accounting window.
    std::erase_if(m_gameObjects, [this](const std::unique_ptr<GameObject>& object)
                  { return std::find(m_enemies.begin(), m_enemies.end(), object.get()) != m_enemies.end(); });
    m_enemies.clear();

    m_waveSpawner->Reset();
    m_waveSpawner->Start();

    // A restart must also revive the player: a dead player is deactivated and
    // stops updating, so waves would spawn around an inert corpse.
    if (m_player)
    {
        const Spark::RespawnPoint spawn =
            m_respawnSystem ? m_respawnSystem->GetBestSpawnPoint(-1) : Spark::RespawnPoint{};
        // Respawn restores the class loadout armor; the old zero armor was an
        // artifact of the manual revive, not a documented restart rule.
        m_player->Respawn(spawn.position.x, spawn.position.y, spawn.position.z);
        if (m_camera)
        {
            m_camera->Console_SetPosition(spawn.position.x, spawn.position.y, spawn.position.z);
            m_camera->Console_SetRotation(spawn.rotation.x, spawn.rotation.y, spawn.rotation.z);
        }
    }

    if (m_hudSystem)
    {
        m_hudSystem->AddKillFeedEntry("", "SURVIVAL", "Hold the arena and clear every wave");
    }

    FPS_CONSOLE("Survival match started - clear every wave!", "SUCCESS");
    return true;
}
