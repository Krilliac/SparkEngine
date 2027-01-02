/**
 * @file MMOEngineSystems.h
 * @brief Wires SparkGameMMO into engine subsystems: weather, abilities, dialogue,
 *        cinematic, AI, animation, events, and localization
 * @author Spark Engine Team
 * @date 2026
 *
 * MMOEngineSystems registers the MMO content supported by public engine APIs,
 * exposes the data-driven ability/animation catalog used by the showcase, and
 * places the Blender-authored TownSquare kit (Assets/Models/MMO/Kit).
 */

#pragma once

#include <Spark/EventBus.h>
#include <Spark/SparkSDK.h>

#include <memory>
#include <string>
#include <vector>

namespace MMO
{

    // =========================================================================
    // MMO-specific event types (published through the engine EventBus)
    // =========================================================================

    /** @brief Fired when a player gains a level. */
    struct PlayerLevelUpEvent
    {
        uint32_t entityId = 0;
        int oldLevel = 0;
        int newLevel = 0;
    };

    /** @brief Fired when loot is distributed to a party or raid. */
    struct LootDistributedEvent
    {
        uint32_t looterId = 0;
        uint32_t itemId = 0;
        uint32_t sourceEntityId = 0;
    };

    /** @brief Fired when a dungeon instance is cleared. */
    struct DungeonClearedEvent
    {
        uint32_t dungeonId = 0;
        float completionTime = 0.0f;
        int partySize = 0;
    };

    // =========================================================================
    // MMOEngineSystems
    // =========================================================================

    /**
     * @class MMOEngineSystems
     * @brief Registers MMO content with engine subsystems and manages event subscriptions
     *
     * Centralizes all engine-system wiring so that Main.cpp stays focused on module
     * lifecycle. Each Register*() method is idempotent and safe to call if the
     * corresponding engine subsystem is unavailable (logs a warning and returns).
     */
    class MMOEngineSystems
    {
      public:
        MMOEngineSystems() = default;
        ~MMOEngineSystems() = default;

        /**
         * @brief Initialize and register all MMO content with engine subsystems
         * @param context Engine context providing subsystem access
         * @return true if at least the core registrations succeeded
         */
        bool Initialize(Spark::IEngineContext* context);

        /** @brief Per-frame update for systems that need ticking (weather sync, etc.) */
        void Update(float deltaTime);

        /** @brief Unsubscribe events and release references */
        void Shutdown();

        // --- Console helpers ---
        std::string GetAbilitySummary() const;
        std::string GetWeatherStatus() const;
        std::string GetCinematicList() const;
        std::string GetLocaleStatus() const;

      private:
        void RegisterWeatherAndTimeOfDay();
        void RegisterAbilities();
        void RegisterDialogueTrees();
        void RegisterCinematicSequences();
        void RegisterBehaviorTrees();
        void RegisterAnimationStateMachines();
        void SubscribeEvents();
        void RegisterLocalization();
        void PlaceTownSquareKit();
        void RemoveTownSquareKit();

        Spark::IEngineContext* m_context = nullptr;

        // TownSquare kit props (MeshRenderer entities) owned by this module
        ::World* m_kitWorld = nullptr;
        std::shared_ptr<bool> m_kitWorldAlive;
        uint64_t m_kitNonce = 0;
        std::vector<uint32_t> m_kitEntities;

        // RAII event handles — automatically unsubscribe on destruction
        std::vector<Spark::SubscriptionHandle> m_eventHandles;

        float m_runtimeSeconds = 0.0f;
        float m_statusSampleTimer = 0.0f;
        float m_sampledWorldHour = 8.0f;
        float m_sampledWeatherIntensity = 0.0f;
        bool m_weatherAvailable = false;
        bool m_initialized = false;
    };

} // namespace MMO
