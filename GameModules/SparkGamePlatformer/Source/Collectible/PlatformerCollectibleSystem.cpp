/**
 * @file PlatformerCollectibleSystem.cpp
 * @brief Collectible placement, collection detection, and tracking
 */

#include "PlatformerCollectibleSystem.h"
#include "Spark/ModuleLog.h"

#include <Spark/ITemplateSceneService.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>

namespace Platformer
{
    namespace
    {
        constexpr float CoinMeshHalfHeight = 0.25f;
    } // namespace

    bool PlatformerCollectibleSystem::Initialize(Spark::IEngineContext* context)
    {
        // The context is only stored; collectible placement and collection are self-contained, so a null
        // context (the level-flow tests) is valid.
        m_context = context;

        BuildDemoCollectibles();
        PlaceCoinMeshes();

        m_initialized = true;

        Spark::ModuleLog::Info(m_context, "[Platformer Collectible] System initialized with {} collectibles",
                               m_collectibles.size());
        return true;
    }

    void PlatformerCollectibleSystem::BuildDemoCollectibles()
    {
        // Level 0 (Green Hills) collectibles
        // Coin trail along the main path
        SpawnCollectibleLine(5.0f, 1.0f, 0.0f, 8, 2.0f, CollectibleType::Coin);

        // Gems on higher platforms
        CollectibleInstance gem{};
        gem.id = m_nextId++;
        gem.type = CollectibleType::Gem;
        gem.posX = 55.0f;
        gem.posY = 14.0f;
        gem.posZ = 0.0f;
        gem.value = 5;
        m_collectibles.push_back(gem);

        gem.id = m_nextId++;
        gem.posX = 72.0f;
        gem.posY = 14.0f;
        m_collectibles.push_back(gem);

        // Stars (3 per level, progressively harder to reach)
        CollectibleInstance star{};
        star.type = CollectibleType::Star;
        star.value = 1;

        star.id = m_nextId++;
        star.posX = 30.0f;
        star.posY = 8.0f;
        star.posZ = 0.0f;
        m_collectibles.push_back(star);

        star.id = m_nextId++;
        star.posX = 60.0f;
        star.posY = 16.0f;
        star.posZ = 0.0f;
        m_collectibles.push_back(star);

        star.id = m_nextId++;
        star.posX = 90.0f;
        star.posY = 20.0f;
        star.posZ = 0.0f;
        m_collectibles.push_back(star);

        // Ability orb: unlocks double jump
        CollectibleInstance abilityOrb{};
        abilityOrb.id = m_nextId++;
        abilityOrb.type = CollectibleType::AbilityOrb;
        abilityOrb.posX = 20.0f;
        abilityOrb.posY = 1.0f;
        abilityOrb.posZ = 0.0f;
        abilityOrb.abilityType = PowerUpType::DoubleJump;
        abilityOrb.value = 0;
        m_collectibles.push_back(abilityOrb);

        abilityOrb.id = m_nextId++;
        abilityOrb.posX = 40.0f;
        abilityOrb.abilityType = PowerUpType::Dash;
        m_collectibles.push_back(abilityOrb);

        abilityOrb.id = m_nextId++;
        abilityOrb.posX = 70.0f;
        abilityOrb.abilityType = PowerUpType::GroundPound;
        m_collectibles.push_back(abilityOrb);

        // Key for a locked gate
        CollectibleInstance key{};
        key.id = m_nextId++;
        key.type = CollectibleType::Key;
        key.posX = 48.0f;
        key.posY = 5.0f;
        key.posZ = 0.0f;
        key.value = 1;
        m_collectibles.push_back(key);

        // Extra life in the secret area
        CollectibleInstance extraLife{};
        extraLife.id = m_nextId++;
        extraLife.type = CollectibleType::ExtraLife;
        extraLife.posX = 85.0f;
        extraLife.posY = 25.0f;
        extraLife.posZ = 5.0f; // Off the main path
        extraLife.value = 1;
        m_collectibles.push_back(extraLife);
    }

    void PlatformerCollectibleSystem::SpawnCollectibleLine(float startX, float y, float z, int count, float spacing,
                                                           CollectibleType type)
    {
        for (int i = 0; i < count; ++i)
        {
            CollectibleInstance item{};
            item.id = m_nextId++;
            item.type = type;
            item.posX = startX + static_cast<float>(i) * spacing;
            item.posY = y;
            item.posZ = z;
            item.value = (type == CollectibleType::Coin) ? 1 : 5;
            m_collectibles.push_back(item);
        }
    }

    std::vector<CollectedPickup> PlatformerCollectibleSystem::CheckCollection(float playerX, float playerY,
                                                                              float playerZ, bool magnetActive)
    {
        std::vector<CollectedPickup> collected;
        float collectionMultiplier = magnetActive ? m_magnetRadius : 1.0f;

        for (size_t index = 0; index < m_collectibles.size(); ++index)
        {
            auto& item = m_collectibles[index];
            if (item.collected)
            {
                continue;
            }

            float dx = item.posX - playerX;
            float dy = item.posY - playerY;
            float dz = item.posZ - playerZ;
            float distSq = dx * dx + dy * dy + dz * dz;
            float radius = item.collectionRadius * collectionMultiplier;

            if (distSq <= radius * radius)
            {
                item.collected = true;
                collected.push_back({item.type, item.abilityType, item.value, item.powerUpDuration});

                if (m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession &&
                    index < m_coinEntities.size() && m_coinEntities[index] != Spark::InvalidTemplateEntity &&
                    m_context && m_context->GetTemplateSceneService() == m_sceneService)
                {
                    m_sceneService->DestroyOwnedEntity(m_sceneSession, m_coinEntities[index]);
                    m_coinEntities[index] = Spark::InvalidTemplateEntity;
                }

                switch (item.type)
                {
                case CollectibleType::Coin:
                    m_coinsCollected += item.value;
                    break;
                case CollectibleType::Gem:
                    m_gemsCollected += item.value;
                    break;
                case CollectibleType::Star:
                    m_starsCollected += item.value;
                    break;
                case CollectibleType::Key:
                    m_keysCollected += item.value;
                    break;
                case CollectibleType::HealthPickup:
                case CollectibleType::AbilityOrb:
                case CollectibleType::ExtraLife:
                    // These are handled by the player controller via callbacks
                    break;
                default:
                    break;
                }
            }
        }

        return collected;
    }

    bool PlatformerCollectibleSystem::HasCollectible(uint32_t id) const
    {
        return std::ranges::any_of(m_collectibles, [id](const CollectibleInstance& item) { return item.id == id; });
    }

    CollectionProgress PlatformerCollectibleSystem::CaptureProgress() const
    {
        CollectionProgress progress;
        for (const auto& item : m_collectibles)
        {
            if (item.collected)
            {
                progress.collectedIds.push_back(item.id);
            }
        }
        std::ranges::sort(progress.collectedIds);
        progress.coins = m_coinsCollected;
        progress.gems = m_gemsCollected;
        progress.stars = m_starsCollected;
        progress.keys = m_keysCollected;
        return progress;
    }

    bool PlatformerCollectibleSystem::RestoreProgress(const CollectionProgress& progress)
    {
        if (progress.coins < 0 || progress.gems < 0 || progress.stars < 0 || progress.keys < 0)
        {
            return false;
        }
        if (!std::ranges::all_of(progress.collectedIds, [this](uint32_t id) { return HasCollectible(id); }))
        {
            return false;
        }

        const bool liveScene = m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession && m_context &&
                               m_context->GetTemplateSceneService() == m_sceneService;
        if (liveScene && m_coinEntities.size() < m_collectibles.size())
        {
            m_coinEntities.resize(m_collectibles.size(), Spark::InvalidTemplateEntity);
        }
        for (size_t index = 0; index < m_collectibles.size(); ++index)
        {
            auto& item = m_collectibles[index];
            item.collected = std::ranges::find(progress.collectedIds, item.id) != progress.collectedIds.end();
            if (!liveScene || index >= m_coinEntities.size())
            {
                continue;
            }
            if (item.collected && m_coinEntities[index] != Spark::InvalidTemplateEntity)
            {
                m_sceneService->DestroyOwnedEntity(m_sceneSession, m_coinEntities[index]);
                m_coinEntities[index] = Spark::InvalidTemplateEntity;
            }
            else if (!item.collected && item.type == CollectibleType::Coin &&
                     m_coinEntities[index] == Spark::InvalidTemplateEntity)
            {
                const Spark::TemplateTransform transform{
                    item.posX, item.posY - CoinMeshHalfHeight, item.posZ, 0.0f, 180.0f, 0.0f, 1.0f, 1.0f, 1.0f};
                m_coinEntities[index] = m_sceneService->CreateMeshProp(
                    m_sceneSession, "Platformer_Coin", "Assets/Models/Platformer/Kit/coin.obj", transform);
            }
        }
        m_coinsCollected = progress.coins;
        m_gemsCollected = progress.gems;
        m_starsCollected = progress.stars;
        m_keysCollected = progress.keys;
        return true;
    }

    void PlatformerCollectibleSystem::ResetLevel(uint32_t levelIndex)
    {
        (void)levelIndex;

        // In a full implementation, this would reset only collectibles belonging
        // to the specified level. For the demo, reset all.
        for (auto& item : m_collectibles)
        {
            item.collected = false;
        }
        if (m_initialized)
        {
            PlaceCoinMeshes();
        }
    }

    LevelCollectionStats PlatformerCollectibleSystem::GetCurrentLevelStats() const
    {
        LevelCollectionStats stats{};
        for (const auto& item : m_collectibles)
        {
            switch (item.type)
            {
            case CollectibleType::Coin:
                stats.totalCoins++;
                if (item.collected)
                {
                    stats.collectedCoins++;
                }
                break;
            case CollectibleType::Gem:
                stats.totalGems++;
                if (item.collected)
                {
                    stats.collectedGems++;
                }
                break;
            case CollectibleType::Star:
                stats.totalStars++;
                if (item.collected)
                {
                    stats.collectedStars++;
                }
                break;
            case CollectibleType::Key:
                stats.totalKeys++;
                if (item.collected)
                {
                    stats.collectedKeys++;
                }
                break;
            default:
                break;
            }
        }
        return stats;
    }

    void PlatformerCollectibleSystem::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        // Update bobbing/spinning animation timer
        m_animationTimer += deltaTime;
    }

    void PlatformerCollectibleSystem::PlaceCoinMeshes()
    {
        RemoveCoinMeshes();
        auto* service = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (!service)
        {
            return; // No scene service (the level-flow tests): collectibles work without meshes.
        }

        const Spark::TemplateSceneSessionId session = service->OpenLiveWorldSession("SparkGamePlatformer.Collectibles");
        if (session == Spark::InvalidTemplateSceneSession)
        {
            return;
        }

        m_sceneService = service;
        m_sceneSession = session;

        // coin (tools/blender/author_platformer_kit.py) is a 0.5 m disc, pivot at its bottom edge, face towards +Z.
        // Collectible positions are item centres, so the mesh is lowered by half its height.
        m_coinEntities.assign(m_collectibles.size(), Spark::InvalidTemplateEntity);
        for (size_t index = 0; index < m_collectibles.size(); ++index)
        {
            const CollectibleInstance& item = m_collectibles[index];
            if (item.type != CollectibleType::Coin || item.collected)
            {
                continue;
            }

            const Spark::TemplateTransform transform{
                item.posX, item.posY - CoinMeshHalfHeight, item.posZ, 0.0f, 180.0f, 0.0f, 1.0f, 1.0f, 1.0f};
            m_coinEntities[index] =
                service->CreateMeshProp(session, "Platformer_Coin", "Assets/Models/Platformer/Kit/coin.obj", transform);
        }
    }

    void PlatformerCollectibleSystem::RemoveCoinMeshes()
    {
        if (m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession && m_context &&
            m_context->GetTemplateSceneService() == m_sceneService)
        {
            for (const Spark::TemplateEntityId entity : m_coinEntities)
            {
                if (entity != Spark::InvalidTemplateEntity)
                {
                    m_sceneService->DestroyOwnedEntity(m_sceneSession, entity);
                }
            }
            m_sceneService->CloseSession(m_sceneSession);
        }
        m_coinEntities.clear();
        m_sceneSession = Spark::InvalidTemplateSceneSession;
        m_sceneService = nullptr;
    }

    void PlatformerCollectibleSystem::Render()
    {
        if (!m_initialized)
        {
            return;
        }

        // Coins are drawn by the engine's RenderSystem from the kit meshes PlaceCoinMeshes adds to the world; here
        // they spin, bob and disappear once collected.
        if (m_sceneService && m_sceneSession != Spark::InvalidTemplateSceneSession && m_context &&
            m_context->GetTemplateSceneService() == m_sceneService && !m_coinEntities.empty())
        {
            const float bob = std::sin(m_animationTimer * m_bobFrequency) * m_bobAmplitude;
            const float spin = std::fmod(180.0f + m_animationTimer * m_spinSpeed, 360.0f);
            const size_t count = std::min(m_coinEntities.size(), m_collectibles.size());
            for (size_t index = 0; index < count; ++index)
            {
                const Spark::TemplateEntityId entity = m_coinEntities[index];
                if (entity == Spark::InvalidTemplateEntity)
                {
                    continue;
                }
                Spark::TemplateTransform transform{};
                if (!m_sceneService->GetTransform(m_sceneSession, entity, transform))
                {
                    continue;
                }
                const CollectibleInstance& item = m_collectibles[index];
                transform.posY = item.posY - CoinMeshHalfHeight + bob;
                transform.rotY = spin;
                m_sceneService->SetTransform(m_sceneSession, entity, transform);
                m_sceneService->SetEntityVisible(m_sceneSession, entity, !item.collected);
            }
        }

        // In a full implementation, this would also render each uncollected item:
        // - Gems: colored crystal with glow
        // - Stars: golden star with pulse
        // - Keys: key model with bob animation
        // - Ability orbs: glowing sphere with particle trail
        // All items use sin(m_animationTimer * m_bobFrequency) * m_bobAmplitude
        // for vertical bobbing and m_spinSpeed for Y-axis rotation.
    }

    void PlatformerCollectibleSystem::Shutdown()
    {
        RemoveCoinMeshes();
        m_collectibles.clear();
        m_initialized = false;
    }

    std::string PlatformerCollectibleSystem::GetCollectionString() const
    {
        auto stats = GetCurrentLevelStats();
        std::string result = "=== Platformer Collectibles ===\n";
        result += "Coins: " + std::to_string(stats.collectedCoins) + "/" + std::to_string(stats.totalCoins) + "\n";
        result += "Gems: " + std::to_string(stats.collectedGems) + "/" + std::to_string(stats.totalGems) + "\n";
        result += "Stars: " + std::to_string(stats.collectedStars) + "/" + std::to_string(stats.totalStars) + "\n";
        result += "Keys: " + std::to_string(stats.collectedKeys) + "/" + std::to_string(stats.totalKeys) + "\n";
        result += "Level pickups left: " + std::to_string(stats.Remaining()) + "\n";
        result += "Total coins (all levels): " + std::to_string(m_coinsCollected) + "\n";
        result += "Total stars (all levels): " + std::to_string(m_starsCollected) + "\n";
        return result;
    }

    void PlatformerCollectibleSystem::RenderDebugUI()
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!ImGui::CollapsingHeader("Platformer Collectibles"))
        {
            return;
        }

        auto stats = GetCurrentLevelStats();
        ImGui::Text("Coins: %d / %d", stats.collectedCoins, stats.totalCoins);
        ImGui::Text("Gems: %d / %d", stats.collectedGems, stats.totalGems);
        ImGui::Text("Stars: %d / %d", stats.collectedStars, stats.totalStars);
        ImGui::Text("Keys: %d / %d", stats.collectedKeys, stats.totalKeys);
        ImGui::Separator();
        ImGui::Text("Global Coins: %d", m_coinsCollected);
        ImGui::Text("Global Stars: %d", m_starsCollected);
#endif
    }

} // namespace Platformer
