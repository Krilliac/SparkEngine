/**
 * @file Game.h
 * @brief Main game class - Spark Arena engine showcase
 * @author Spark Engine Team
 * @date 2025
 *
 * The Game class serves as the central coordinator for all game systems,
 * managing the main game loop, scene updates, rendering operations, and
 * coordination between all engine subsystems including graphics, input,
 * physics, networking, AI, animation, and more. This is the primary
 * showcase module demonstrating Spark Engine capabilities.
 */

#pragma once
#include <Spark/NativeInput.h>
#include <Spark/NativeGraphics.h>


#include "Spark/SparkExport.h"
#include "Spark/IEngineContext.h"
#include <Spark/NativeTypes.h>
#include "ClassSystem.h"
#include "VehicleSystem.h"
#include "GravitySystem.h"
#include "InteractiveObject.h"
#include "GameMechanics.h"
#include "GameMode.h"
#include "HUDSystem.h"
#include "InventorySystem.h"
#include "QuestSystem.h"
#include "Enemy.h"
#include "WaveSpawner.h"
#include "ProgressionSystem.h"
#include "LootSystem.h"
#include "FPSLocalProfile.h"
#include "FPSArenaAutopilot.h"
#include <Spark/NetworkStats.h>
#include "Game/FPSWeatherPort.h"
#include "Game/FPSWeatherIntegration.h"
#include <memory>
#include <string>
#include <vector>

// Forward declarations for engine systems wired into the game
namespace Spark
{
    class SubscriptionHandle;
    class DialogueSystem;
    class DestructionSystem;
    class SaveSystem;
    class AudioEngine;
    class MusicManager;
    class CoroutineScheduler;
} // namespace Spark

// Forward declarations
class GraphicsEngine;
class InputManager;
class SparkEngineCamera;
class GameObject;
class Player;
class ProjectilePool;
class PhysicsSystem;
namespace SparkFPS
{
    class FPSMultiplayerSystem;
}
namespace Spark
{
    class EventBus;
}

#include <Spark/CubeObject.h>
#include <Spark/PlaneObject.h>
#include <Spark/SphereObject.h>
class SceneManager;

using SparkEditor::PlayerClass;

/**
 * @brief Main game controller class managing the game loop and scene
 * 
 * The Game class is responsible for coordinating all game systems and managing
 * the main game loop. It handles initialization of game objects, processing
 * user input, updating game state, and rendering the scene. This class serves
 * as the bridge between the engine systems and the actual game content.
 * 
 * All rendering is now handled through the unified GraphicsEngine system.
 * 
 * @note The Game class does not own the graphics or input systems, but holds references
 * @warning Ensure Initialize() is called before any Update() or Render() operations
 */
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4251) // class needs dll-interface
#pragma warning(disable : 4275) // non dll-interface class used as base
#endif

class SPARK_GAME_API Game
{
  public:
    /**
     * @brief Default constructor
     * 
     * Initializes member variables to safe default values. The actual game
     * systems are set up in the Initialize() method.
     */
    Game();

    /**
     * @brief Destructor
     * 
     * Automatically calls Shutdown() to ensure proper cleanup of all game systems.
     */
    ~Game();

    /**
     * @brief Initialize the game systems and scene
     * 
     * Sets up all game systems including camera, player, projectile pool,
     * and creates initial test objects in the scene. All rendering is handled
     * by the unified GraphicsEngine system.
     * 
     * @param graphics Pointer to the initialized graphics engine
     * @param input Pointer to the initialized input manager
     * @return HRESULT indicating success or failure of game initialization
     * @note The graphics and input pointers are stored but not owned by Game
     */
    HRESULT Initialize(GraphicsEngine* graphics, InputManager* input);

    /**
     * @brief Clean up all game systems and objects
     * 
     * Shuts down all game subsystems and clears the scene. Safe to call
     * multiple times.
     */
    void Shutdown();

    /**
     * @brief Update the game state for the current frame
     * 
     * Processes input, updates camera, updates all game objects, and handles
     * game logic. Called once per frame during the main game loop.
     * 
     * @param deltaTime Time elapsed since the last frame in seconds
     * @note If the game is paused, this method returns immediately
     */
    void Update(float deltaTime);

    /**
     * @brief Render the current frame using unified graphics system
     * 
     * Uses the unified GraphicsEngine rendering pipeline to render all
     * visible game objects. No legacy rendering paths remain.
     */
    void Render();

    /**
     * @brief Pause the game simulation
     * 
     * Stops game updates while maintaining rendering. Useful for pause menus
     * or when the game window loses focus.
     */
    void Pause() { m_isPaused = true; }

    /**
     * @brief Resume the game simulation
     * 
     * Resumes game updates from a paused state.
     */
    void Resume() { m_isPaused = false; }

    /**
     * @brief Check if the game is currently paused
     * @return true if game is paused, false if running
     */
    bool IsPaused() const { return m_isPaused; }

    // ============================================================================
    // ENHANCED CONSOLE INTEGRATION METHODS - Full Cross-Code Hooking
    // ============================================================================

    /**
     * @brief Apply physics settings from console to game systems
     * @param gravity Gravity force to apply
     * @param playerSpeed Player movement speed multiplier
     * @param jumpHeight Player jump height
     * @param friction Movement friction coefficient
     */
    void ApplyPhysicsSettings(float gravity, float playerSpeed, float jumpHeight, float friction);

    /**
     * @brief Apply camera settings from console to camera system
     * @param fov Field of view in degrees
     * @param sensitivity Mouse sensitivity multiplier
     * @param invertY Whether to invert Y-axis for mouse look
     */
    void ApplyCameraSettings(float fov, float sensitivity, bool invertY);

    /**
     * @brief Apply debug settings from console to game systems
     * @param godMode Enable god mode (invincibility)
     * @param noclip Enable noclip (disable collision)
     * @param infiniteAmmo Enable infinite ammunition
     */
    void ApplyDebugSettings(bool godMode, bool noclip, bool infiniteAmmo);

    /**
     * @brief Get performance statistics for console display
     * @param outDrawCalls Reference to store current draw call count
     * @param outTriangles Reference to store current triangle count
     * @param outActiveObjects Reference to store active object count
     */
    void GetPerformanceStats(int& outDrawCalls, int& outTriangles, int& outActiveObjects) const;

    /**
     * @brief Teleport player to specific coordinates via console
     * @param x Target X coordinate
     * @param y Target Y coordinate  
     * @param z Target Z coordinate
     */
    void TeleportPlayer(float x, float y, float z);

    /**
     * @brief Spawn a new object in the scene via console
     * @param type Object type to spawn ("cube", "sphere", "wall", etc.)
     * @param x Spawn X coordinate
     * @param y Spawn Y coordinate
     * @param z Spawn Z coordinate
     * @return True if object was spawned successfully
     */
    bool SpawnObject(const std::string& type, float x, float y, float z);

    /**
     * @brief Delete an object from the scene by index
     * @param index Index of object to delete
     * @return True if object was deleted successfully
     */
    bool DeleteObject(size_t index);

    /**
     * @brief Clear all non-essential objects from the scene
     * @param keepPlayer Whether to preserve the player object
     */
    void ClearScene(bool keepPlayer = true);

    /**
     * @brief Set time scale for the entire game simulation
     * @param scale Time scale multiplier (1.0 = normal, 0.5 = half speed, 2.0 = double speed)
     */
    void SetTimeScale(float scale);

    /**
     * @brief Get the current time scale
     * @return Current time scale multiplier
     */
    float GetTimeScale() const { return m_timeScale; }

    /**
     * @brief Check if FPS counter display is enabled
     * @return true if FPS counter should be shown
     */
    bool GetShowFPS() const { return m_showFPS; }

    // ============================================================================
    // ENHANCED ACCESSOR METHODS - Full System Integration
    // ============================================================================

    /**
     * @brief Get player instance for console integration
     * @return Pointer to player object (may be null)
     */
    Player* GetPlayer() const { return m_player.get(); }

    /**
     * @brief Get camera instance for console integration
     * @return Pointer to camera object (may be null)
     */
    SparkEngineCamera* GetCamera() const { return m_camera.get(); }

    /**
     * @brief Get scene manager instance for console integration
     * @return Pointer to scene manager object (may be null)
     */
    SceneManager* GetSceneManager() const { return m_sceneManager.get(); }

    /**
     * @brief Get projectile pool instance for console integration
     * @return Pointer to projectile pool object (may be null)
     */
    ProjectilePool* GetProjectilePool() const { return m_projectilePool.get(); }

    /**
     * @brief Get class system instance
     * @return Pointer to class system (may be null before init)
     */
    Spark::ClassSystem* GetClassSystem() const { return m_classSystem.get(); }

    // ============================================================================
    // CLASS SYSTEM METHODS
    // ============================================================================

    /**
     * @brief Switch the player's class
     * @param classType The class to switch to
     */
    void SetPlayerClass(PlayerClass classType);

    /**
     * @brief Get current player class
     * @return Current PlayerClass
     */
    PlayerClass GetPlayerClass() const;

    /**
     * @brief Cycle to next class (for class selection UI)
     */
    void CycleNextClass();

    /**
     * @brief Cycle to previous class
     */
    void CyclePrevClass();

    /**
     * @brief Create the enhanced combat arena level
     */
    void CreateCombatArena();

    // ============================================================================
    // INTEGRATED SYSTEMS - GameMode, HUD, Inventory, Quests, Events
    // ============================================================================

    /**
     * @brief Set the engine context for SDK v2 subsystem access
     * @param context Engine service locator — stored for lifetime of Game
     */
    void SetEngineContext(Spark::IEngineContext* context);
    /// Attach the non-owning module weather capability at the Core/Main boundary.
    void SetWeatherPort(SparkGameFPS::IFPSWeatherPort* port) { m_weatherIntegration.Bind(port); }
    void ClearWeatherPort() { m_weatherIntegration.Clear(); }
    bool SetWeatherPreset(SparkGameFPS::WeatherPreset preset, float intensity, float transitionSeconds)
    {
        return m_weatherIntegration.SetWeather(preset, intensity, transitionSeconds);
    }

    /** @brief Get the engine context */
    Spark::IEngineContext* GetEngineContext() const { return m_engineContext; }

    /** @brief Set physics system on all projectile pools */
    void SetPhysicsSystem(PhysicsSystem* ps);

    /** @brief Connect the engine's event bus for cross-system communication */
    void SetEventBus(Spark::EventBus* bus);

    /** @brief Get the game mode manager */
    Spark::GameMode* GetGameMode() const { return m_gameMode.get(); }

    /** @brief Get the HUD system */
    Spark::HUDSystem* GetHUDSystem() const { return m_hudSystem.get(); }

    /** @brief Get the item registry for inventory lookups */
    Spark::ItemRegistry& GetItemRegistry() { return m_itemRegistry; }

    /** @brief Get the quest registry for quest lookups */
    Spark::QuestRegistry& GetQuestRegistry() { return m_questRegistry; }

    /** @brief Get the player's inventory component */
    Spark::InventoryComponent& GetPlayerInventory() { return m_playerInventory; }

    /** @brief Get the player's quest journal */
    Spark::QuestJournalComponent& GetPlayerQuests() { return m_playerQuests; }

    // ============================================================================
    // NEW SYSTEMS - Vehicles, Gravity Zones, Interactions, Game Mechanics
    // ============================================================================

    /**
     * @brief Get the vehicle system
     */
    Spark::VehicleSystem* GetVehicleSystem() const { return m_vehicleSystem.get(); }

    /**
     * @brief Get the gravity system
     */
    Spark::GravitySystem* GetGravitySystem() const { return m_gravitySystem.get(); }

    /**
     * @brief Get the interaction system
     */
    Spark::InteractionSystem* GetInteractionSystem() const { return m_interactionSystem.get(); }

    /**
     * @brief Get the damage zone system
     */
    Spark::DamageZoneSystem* GetDamageZoneSystem() const { return m_damageZoneSystem.get(); }

    /**
     * @brief Get the respawn system
     */
    Spark::RespawnSystem* GetRespawnSystem() const { return m_respawnSystem.get(); }

    /** @brief Non-owning enemy roster, for state validation and scoring. */
    const std::vector<Enemy*>& GetEnemies() const { return m_enemies; }

    /**
     * @brief True when a D3D11 device was available at initialization.
     *
     * False under a device-less (NullRHI/headless) host: gameplay state is fully
     * built, GPU resource creation and rendering are skipped.
     */
    bool IsRenderingEnabled() const { return m_renderingEnabled; }

    // ============================================================================
    // LOCAL PROFILE PERSISTENCE
    // ============================================================================

    /** @brief Snapshot the declared local profile (progression, class, loadout, score). */
    Spark::FPSLocalProfile CaptureLocalProfile() const;

    /** @brief Apply a loaded profile to progression, the player, and the game mode. */
    void ApplyLocalProfile(const Spark::FPSLocalProfile& profile);

    /**
     * @brief Write the world plus the local profile to the quicksave slot.
     * @param outMessage Human-readable result, suitable for the console.
     * @return false when the save system is unavailable or the write failed.
     */
    bool QuickSaveProfile(std::string& outMessage);

    /**
     * @brief Restore the world plus the local profile from the quicksave slot.
     * @param outMessage Human-readable result, suitable for the console.
     * @return false when no quicksave exists or the restore failed.
     */
    bool QuickLoadProfile(std::string& outMessage);

    /** @brief Save slot the quicksave/quickload console commands use. */
    static constexpr const char* kQuickSaveSlot = "fps_quicksave";

    /**
     * @brief Spawn a vehicle at a position
     */
    Spark::Vehicle* SpawnVehicle(SparkEditor::VehicleType type, float x, float y, float z);

    /**
     * @brief Player enters nearest vehicle
     */
    bool PlayerEnterNearestVehicle();

    /**
     * @brief Player exits current vehicle
     */
    bool PlayerExitVehicle();

    /**
     * @brief Spawn an enemy at a position
     * @param type Enemy archetype
     * @param x X coordinate
     * @param y Y coordinate
     * @param z Z coordinate
     * @return Pointer to spawned enemy (null on failure)
     */
    Enemy* SpawnEnemy(EnemyType type, float x, float y, float z);

    /**
     * @brief Get the number of alive enemies
     */
    size_t GetAliveEnemyCount() const;

    // ============================================================================
    // NEW GAMEPLAY SYSTEMS - Waves, Progression, Loot
    // ============================================================================

    /** @brief Get the wave spawner system */
    Spark::WaveSpawner* GetWaveSpawner() const { return m_waveSpawner.get(); }

    /** @brief Get the progression/leveling system */
    Spark::ProgressionSystem* GetProgression() const { return m_progression.get(); }

    /** @brief Get the loot drop/power-up system */
    Spark::LootSystem* GetLootSystem() const { return m_lootSystem.get(); }

    /** @brief Start or restart the playable wave-based survival match. */
    bool StartWaves();

    /** @brief Build a human-readable snapshot of the live arena state. */
    [[nodiscard]] std::string GetStatusString() const;

    /** @brief Render the player-facing tactical HUD and pause/loadout overlay. */
    void RenderHUD();

    /** @brief Render the editor-facing arena controls and live status panel. */
    void RenderDebugUI();

    /**
     * @brief Start or stop the arena autopilot (developer command `fps_autoplay`).
     * @return false when there is no live player, camera, input, game mode or respawn system to drive.
     */
    bool SetArenaAutopilot(bool enabled);

    /**
     * @brief Get current scene object count
     * @return Number of active game objects in scene
     */
    size_t GetSceneObjectCount() const { return m_gameObjects.size(); }

    /**
     * @brief Get game object by index for console manipulation
     * @param index Index of object to retrieve
     * @return Pointer to game object (null if index invalid)
     */
    GameObject* GetGameObject(size_t index) const
    {
        return (index < m_gameObjects.size()) ? m_gameObjects[index].get() : nullptr;
    }

    // ============================================================================
    // ENHANCED GRAPHICS INTEGRATION METHODS
    // ============================================================================

    /**
     * @brief Apply graphics settings from console
     * @param wireframe Enable wireframe rendering mode
     * @param vsync Enable vertical synchronization
     * @param showFPS Display FPS counter
     */
    void ApplyGraphicsSettings(bool wireframe, bool vsync, bool showFPS);

    /**
     * @brief Get current graphics performance metrics
     * @param outFrameTime Reference to store frame time in milliseconds
     * @param outRenderTime Reference to store render time in milliseconds
     * @param outUpdateTime Reference to store update time in milliseconds
     */
    void GetGraphicsPerformance(float& outFrameTime, float& outRenderTime, float& outUpdateTime) const;

    /**
     * @brief Force graphics engine refresh with new settings
     */
    void RefreshGraphicsSettings();

    // ============================================================================
    // ENHANCED SCENE MANAGEMENT METHODS
    // ============================================================================

    /**
     * @brief Load a scene file via console
     * @param scenePath Path to scene file to load
     * @return True if scene loaded successfully
     */
    bool LoadScene(const std::string& scenePath);

    /**
     * @brief Save current scene to file via console
     * @param scenePath Path where to save scene file
     * @return True if scene saved successfully
     */
    bool SaveScene(const std::string& scenePath);

    /**
     * @brief Get list of available scenes
     * @return Vector of scene file paths (UTF-8)
     */
    std::vector<std::string> GetAvailableScenes() const;

    /**
     * @brief Create a test scene with predefined objects
     * @param sceneType Type of test scene to create
     */
    void CreateTestScene(const std::string& sceneType);

    // ============================================================================
    // NETWORKING SYSTEM
    // ============================================================================

#ifdef ENABLE_NETWORKING
    /**
     * @brief Start a local server for multiplayer
     * @param port Server listen port (default 27015)
     * @param maxClients Maximum connected clients
     * @return true if server started successfully
     */
    bool StartServer(uint16_t port = 27015, int maxClients = 32);

    /**
     * @brief Connect to a remote server
     * @param address Server IP address or hostname
     * @param port Server port
     * @return true if connection initiated
     */
    bool ConnectToServer(const std::string& address, uint16_t port = 27015);

    /**
     * @brief Disconnect from current server or stop hosting
     */
    void DisconnectNetwork();

    /**
     * @brief Check if networking is active (server or client)
     */
    bool IsNetworkActive() const;

    /**
     * @brief Get network role description string
     */
    std::string GetNetworkStatus() const;

    /**
     * @brief Get network statistics (ping, packet loss, etc.)
     */
    Spark::Net::NetworkStats GetNetworkStats() const;
#endif // ENABLE_NETWORKING

  private:
    // One strict, locale-independent parser for authored camera clipping in
    // both startup and scene reload paths.
    static bool ParseAuthoredFiniteFloat(const std::string& text, float& value);

    // Bind the trusted module project root after any scene load so authored
    // material paths remain functional for both startup and console reloads.
    void BindSceneMaterialRoots();

    // Log the startup scene identity marker: the authored scene's name and node
    // count, or that only the procedural fallback arena is live. Package smokes
    // read this marker because the fallback arena renders a plausible frame.
    void LogSceneIdentity(bool sceneLoaded, const std::wstring& scenePath) const;

    // Invalidate cached authored/procedural BasicMaterials after a successful
    // scene replacement so the next render observes on-disk material edits.
    void InvalidateSceneBasicMaterials();

    // Re-apply authored camera, respawn, and wave-spawn state after a console
    // scene reload.  Startup performs the same bindings while constructing the
    // systems; reloads must not leave those systems pointing at the old scene.
    void RefreshAuthoredSceneRuntimeState();

    /**
     * @brief Update the camera based on input and game state
     * @param dt Delta time for frame-rate independent movement
     */
    void UpdateCamera(float dt);

    /**
     * @brief Update all game objects in the scene
     * @param dt Delta time for frame-rate independent updates
     */
    void UpdateGameObjects(float dt);

    /**
     * @brief Process input and translate to game actions
     * @param dt Delta time for frame-rate independent input handling
     */
    void HandleInput(float dt);

    // Default-off, read-only observations of actual production input dispatch.
    void BeginInputObservation() noexcept;
    void RecordInputObservation(const char* phase) noexcept;
    void EndInputObservation() noexcept;
    void RecordArenaObservation() noexcept;
    bool m_arenaTrace = false;
    unsigned int m_arenaSamples = 0;
    int m_previousArenaKeys = -1;
    SparkFPS::ArenaLoopTally m_previousArenaTally{};
    bool m_inputObservationChecked = false;
    bool m_inputObservationEnabled = false;
    bool m_inputObservationFailed = false;
    bool m_inputObservationWanted = false;
    bool m_inputObservationTransferred = false;
    unsigned long long m_inputObservationUpdate = 0;
    unsigned long long m_inputObservationOperation = 0;
    unsigned int m_inputObservationRecords = 0;
    size_t m_inputObservationBytes = 0;
    unsigned int m_inputObservationMask = 0;
    unsigned int m_inputObservationPreviousMask = ~0u;
    unsigned int m_inputObservationStableFrames = 0;
    unsigned int m_inputObservationPressed = 0;
    unsigned int m_inputObservationReleased = 0;
    int m_inputObservationAction = 0; // none/save/load/conflict = 0/1/2/3
    int m_inputObservationResult = -1;
    int m_inputObservationReason = 0; // none/missing quicksave = 0/1
    Spark::FPSLocalProfile m_inputObservationTransfer;


    /// @brief Step the arena autopilot when enabled and fire when it is on target.
    void UpdateArenaAutopilot(float dt);

    /// @brief Synchronize live player spread, radar blips, and interaction prompts to HUDSystem.
    void SyncHUDTelemetry();

    /**
     * @brief Create initial test objects for the scene
     *
     * Populates the scene with basic objects for testing and demonstration
     * purposes. Called during initialization.
     */
    void CreateTestObjects();

    /// @brief Initialize interactive objects (doors, pickups, jump pads, etc.)
    void InitializeInteractionObjects();

    /// @brief Initialize GameMode, HUD, and wire event callbacks
    void InitializeGameModeAndHUD();

    /// @brief Register item definitions and configure player inventory
    void InitializeInventorySystem();

    /// @brief Register quest definitions and start initial quests
    void InitializeQuestSystem();

    /// @brief Initialize respawn points and spawn vehicles
    void InitializeRespawnAndVehicles();

    /// @brief Spawn enemy waves in the arena
    void InitializeEnemies();

    /// @brief Initialize wave spawner, progression, and loot systems
    void InitializeGameplaySystems();

    /// @brief Wire audio, weather, destruction, dialogue, and save systems
    void InitializeEngineSystems();

    // Engine-side pointers (not owned)
    Spark::IEngineContext* m_engineContext{nullptr}; ///< SDK v2 engine context
    SparkGameFPS::FPSWeatherIntegration m_weatherIntegration;
    bool m_engineSystemsInitialized{false}; ///< SDK-v2 services were wired after context attachment
    Spark::NativeGraphics NativeRenderer() const { return Spark::NativeGraphics(*m_graphics); }
    GraphicsEngine* m_graphics{nullptr}; ///< Reference to graphics engine
    Spark::NativeInput NativeControls() const { return Spark::NativeInput(*m_input); }
    InputManager* m_input{nullptr}; ///< Reference to input manager

    // Sub-systems owned by Game (unified system - no separate shader management)
    std::unique_ptr<SparkEngineCamera> m_camera;       ///< First-person camera system
    std::unique_ptr<Player> m_player;                  ///< Player controller
    std::unique_ptr<ProjectilePool> m_projectilePool;  ///< Projectile object pool
    std::unique_ptr<SceneManager> m_sceneManager;      ///< Scene management
    std::unique_ptr<Spark::ClassSystem> m_classSystem; ///< Class system for loadouts/abilities

    // New systems - Vehicles, Gravity, Interactions, Game Mechanics
    std::unique_ptr<Spark::VehicleSystem> m_vehicleSystem;         ///< Vehicle management
    std::unique_ptr<Spark::GravitySystem> m_gravitySystem;         ///< Gravity zone system
    std::unique_ptr<Spark::InteractionSystem> m_interactionSystem; ///< Interactive objects
    std::unique_ptr<Spark::DamageZoneSystem> m_damageZoneSystem;   ///< Environmental hazards
    std::unique_ptr<Spark::RespawnSystem> m_respawnSystem;         ///< Respawn & scoring

    // Gameplay systems - Waves, Progression, Loot
    std::unique_ptr<Spark::WaveSpawner> m_waveSpawner;       ///< Wave-based enemy spawning
    std::unique_ptr<Spark::ProgressionSystem> m_progression; ///< XP and leveling
    std::unique_ptr<Spark::LootSystem> m_lootSystem;         ///< Loot drops and power-ups

    // Integrated systems - GameMode, HUD, Inventory, Quests
    std::unique_ptr<Spark::GameMode> m_gameMode;                 ///< FPS game mode (scoring, rounds)
    std::unique_ptr<Spark::HUDSystem> m_hudSystem;               ///< Heads-up display
    Spark::ItemRegistry m_itemRegistry;                          ///< Item definitions
    Spark::InventoryComponent m_playerInventory;                 ///< Player inventory data
    Spark::QuestRegistry m_questRegistry;                        ///< Quest definitions
    Spark::QuestJournalComponent m_playerQuests;                 ///< Player quest journal
    Spark::EventBus* m_eventBus{nullptr};                        ///< Engine event bus (not owned)
    std::vector<Spark::SubscriptionHandle> m_eventSubscriptions; ///< Keeps EventBus callbacks active

#ifdef ENABLE_NETWORKING
    /**
     * @brief Tick the FPS multiplayer session and send local input at its fixed 60 Hz step.
     * @param dt Frame delta (seconds)
     */
    void UpdateMultiplayer(float dt);

    /**
     * @brief Apply the session's local-player verdict (health, death, respawn, reconcile snap) to m_player.
     * @param multiplayer The FPS session that owns the logic; this is only the thin applier.
     */
    void ApplyMultiplayerResults(SparkFPS::FPSMultiplayerSystem& multiplayer);

    bool m_networkInitialized{false};      ///< Whether a multiplayer session initialized NetworkManager
    float m_networkInputAccumulator{0.0f}; ///< Unsent simulated time toward the next 60 Hz input
#endif

    // Scene objects
    std::unique_ptr<Mesh> m_rangeBackdrop; ///< Visual-only layer for the built-in arena, outside gameplay IDs.
    std::vector<std::unique_ptr<GameObject>> m_gameObjects; ///< All game objects in the scene
    std::vector<Enemy*> m_enemies;                          ///< Non-owning refs to enemies in m_gameObjects

    SparkFPS::FPSArenaAutopilot m_arenaAutopilot;           ///< Developer arena-loop driver (off by default)
    std::vector<DirectX::XMFLOAT3> m_arenaAutopilotTargets; ///< Reused per-frame target list (no steady-state alloc)

    bool m_isPaused{false};   ///< Current pause state of the game
    bool m_isShutDown{false}; ///< Guards against double-shutdown

    // Console integration state
    float m_timeScale{1.0f};           ///< Global time scale multiplier for console control
    bool m_godModeEnabled{false};      ///< God mode state for console debugging
    bool m_noclipEnabled{false};       ///< Noclip state for console debugging
    bool m_infiniteAmmoEnabled{false}; ///< Infinite ammo state for console debugging
    bool m_showFPS{false};             ///< Whether to display FPS counter

    // Engine system integration state
    bool m_audioInitialized{false};       ///< Audio engine is available and wired
    bool m_weatherActive{false};          ///< Weather system is providing environment data
    bool m_dialogueActive{false};         ///< A dialogue conversation is in progress
    bool m_renderingEnabled{true};        ///< A D3D11 device was available at init
    bool m_saveSystemReady{false};        ///< Save system reachable through the engine context
    float m_playTime{0.0f};               ///< Total play time for save metadata (seconds)
    float m_weatherTransitionTimer{0.0f}; ///< Timer for cycling weather presets
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif
