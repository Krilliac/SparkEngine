/**
 * @file IEngineContext.h
 * @brief Service locator interface for accessing engine subsystems
 *
 * IEngineContext is the primary interface through which game modules access
 * engine functionality. The engine creates a concrete implementation and
 * passes it to each module during OnLoad(). Modules should store this
 * pointer and use it to access graphics, input, physics, and other systems.
 *
 * This replaces the old approach of passing individual system pointers
 * (GraphicsEngine*, InputManager*) to IGameModule::Initialize().
 */

#pragma once

#include <cstdint>
#include "Spark/ServiceInterfaces.h"
#include "Spark/IWeatherService.h"
#include "Spark/ITemplateSceneService.h"

#include "Spark/Version.h"

// Forward declarations — engine types accessible through the context.
// Native actor modules can use the public NativeGraphics, NativeInput and
// NativePhysics views without including the concrete engine headers.
class GraphicsEngine;
class InputManager;
class Timer;
class AudioEngine;
class PhysicsSystem;
class SceneManager;
class AngelScriptEngine;
class AssetPipeline;
class World;
class SparkEngineCamera;

namespace Spark
{

    class EventBus;
    class ISaveService;
    class IDialogueService;
    class IDestructionService;
    class IReplayService;

    namespace Animation
    {
        class AnimationManager;
        using AnimationSystem = AnimationManager;
    } // namespace Animation

    namespace AI
    {
        class AISystem;
    }

    namespace Cinematic
    {
        class SequencerManager;
        class ISequenceService;
    } // namespace Cinematic

    namespace Gameplay
    {
        class AbilitySystem;
        class WeaponSystem;
        class ConditionSystem;
        class InstanceManager;
    } // namespace Gameplay

    namespace VR
    {
        class VRSystem;
    }

    namespace Streaming
    {
        class SeamlessAreaManager;
    }

    namespace Audio
    {
        class MusicManager;
        class IMusicService;
    } // namespace Audio

    class VirtualFileSystem;
    class ILogger;
    class IConsole;
    class IStateValidation;

    namespace Net
    {
        class NetworkManager;
    }
    using NetworkManager = Net::NetworkManager;
    class SaveSystem;
    class CoroutineScheduler;
    class LocalFileCache;
    class AssetRegistry;
    class WeatherSystem;
    class TimeOfDaySystem;
    class DialogueSystem;
    class ModSystem;
    class ReplaySystem;
    class LocalizationSystem;
    class TweenSystem;
    class DestructionSystem;
    class InvalidStateDetector;
    class ComponentSerializerRegistry;

    namespace UI
    {
        class UISystem;
    }

    /**
     * @brief Service locator providing access to all engine subsystems
     *
     * Game modules receive an IEngineContext* during OnLoad() and use it
     * to query for engine services. This decouples modules from the engine's
     * internal structure and allows the engine to evolve without breaking
     * the module API.
     *
     * Prefer using IEngineContext over global variables (g_graphics, g_input, etc.)
     * which are deprecated and will be removed in a future release.
     *
     * All optional getters return nullptr when the subsystem is not initialized
     * or disabled. Always null-check before use.
     */
    class IEngineContext
    {
      public:
        virtual ~IEngineContext() = default;

        // =====================================================================
        // Core subsystems (always available after engine init)
        // =====================================================================

        /** @brief Get the graphics/rendering engine */
        virtual GraphicsEngine* GetGraphics() = 0;
        virtual const GraphicsEngine* GetGraphics() const = 0;

        /** @brief Get the input manager */
        virtual InputManager* GetInput() = 0;
        virtual const InputManager* GetInput() const = 0;

        /** @brief Get the frame timer */
        virtual Timer* GetTimer() = 0;
        virtual const Timer* GetTimer() const = 0;

        /** @brief Get the event bus for publish/subscribe messaging */
        virtual EventBus* GetEventBus() = 0;
        virtual const EventBus* GetEventBus() const = 0;

        // =====================================================================
        // Optional subsystems (may return nullptr if not initialized/disabled)
        // =====================================================================

        /** @brief Get the audio engine */
        virtual ::AudioEngine* GetAudio() = 0;
        virtual const ::AudioEngine* GetAudio() const = 0;

        /** @brief Get the physics system */
        virtual PhysicsSystem* GetPhysics() = 0;
        virtual const PhysicsSystem* GetPhysics() const = 0;

        /** @brief Get the animation system (the engine's AnimationManager; registered by the gameplay lifecycle) */
        virtual Animation::AnimationSystem* GetAnimation() { return nullptr; }
        virtual const Animation::AnimationSystem* GetAnimation() const { return nullptr; }

        /** @brief Get the AI system (owned by AIIntegratedSystem; registered by the gameplay lifecycle) */
        virtual AI::AISystem* GetAI() { return nullptr; }
        virtual const AI::AISystem* GetAI() const { return nullptr; }

        /** @brief Get the network manager (requires ENABLE_NETWORKING) */
        virtual NetworkManager* GetNetwork() { return nullptr; }
        virtual const NetworkManager* GetNetwork() const { return nullptr; }

        /** @brief Get the network lifecycle interface (DI-friendly). */
        virtual INetworkService* GetNetworkService() { return nullptr; }
        virtual const INetworkService* GetNetworkService() const { return nullptr; }

        /** @brief Get the telemetry lifecycle interface (DI-friendly). */
        virtual ITelemetryService* GetTelemetryService() { return nullptr; }
        virtual const ITelemetryService* GetTelemetryService() const { return nullptr; }

        /** @brief Get the gameplay tag lifecycle interface (DI-friendly). */
        virtual IGameplayTagService* GetGameplayTagService() { return nullptr; }
        virtual const IGameplayTagService* GetGameplayTagService() const { return nullptr; }

        /** @brief Get the ECS world for entity/component access */
        virtual ::World* GetWorld() { return nullptr; }
        virtual const ::World* GetWorld() const { return nullptr; }

        /**
         * @brief Get the scene manager
         *
         * The engine runtime does not own a SceneManager: it is registered only by
         * a host (editor or game) that creates one, so this is nullptr in the
         * stock windowed and headless entry points.
         */
        virtual SceneManager* GetSceneManager() { return nullptr; }
        virtual const SceneManager* GetSceneManager() const { return nullptr; }

        /** @brief Get the AngelScript engine (requires scripting enabled) */
        virtual AngelScriptEngine* GetScriptEngine() { return nullptr; }
        virtual const AngelScriptEngine* GetScriptEngine() const { return nullptr; }

        /** @brief Get the save system */
        virtual SaveSystem* GetSaveSystem() { return nullptr; }
        virtual const SaveSystem* GetSaveSystem() const { return nullptr; }

        /** @brief Get the asset pipeline for model/texture/audio loading */
        virtual ::AssetPipeline* GetAssetPipeline() { return nullptr; }
        virtual const ::AssetPipeline* GetAssetPipeline() const { return nullptr; }

        /** @brief Get the coroutine scheduler for async tasks */
        virtual CoroutineScheduler* GetCoroutineScheduler() { return nullptr; }
        virtual const CoroutineScheduler* GetCoroutineScheduler() const { return nullptr; }

        /** @brief Get the local file cache */
        virtual LocalFileCache* GetFileCache() { return nullptr; }
        virtual const LocalFileCache* GetFileCache() const { return nullptr; }

        /** @brief Get the asset registry for handle-based asset lookups */
        virtual AssetRegistry* GetAssetRegistry() { return nullptr; }
        virtual const AssetRegistry* GetAssetRegistry() const { return nullptr; }

        /** @brief Get the weather system */
        virtual WeatherSystem* GetWeather() { return nullptr; }
        virtual const WeatherSystem* GetWeather() const { return nullptr; }

        /** @brief Get the time-of-day system (day/night cycle) */
        virtual TimeOfDaySystem* GetTimeOfDay() { return nullptr; }
        virtual const TimeOfDaySystem* GetTimeOfDay() const { return nullptr; }

        /** @brief Get the UI system */
        virtual UI::UISystem* GetUI() { return nullptr; }
        virtual const UI::UISystem* GetUI() const { return nullptr; }

        /** @brief Get the dialogue system */
        virtual DialogueSystem* GetDialogue() { return nullptr; }
        virtual const DialogueSystem* GetDialogue() const { return nullptr; }

        /** @brief Get the modding system */
        virtual ModSystem* GetModSystem() { return nullptr; }
        virtual const ModSystem* GetModSystem() const { return nullptr; }

        /** @brief Get the replay recording/playback system */
        virtual ReplaySystem* GetReplay() { return nullptr; }
        virtual const ReplaySystem* GetReplay() const { return nullptr; }

        /**
         * @brief Get the localization/i18n system
         *
         * Registered by the gameplay lifecycle. No language table is loaded by the
         * engine itself; a game calls LoadLanguage() with its own string files.
         */
        virtual LocalizationSystem* GetLocalization() { return nullptr; }
        virtual const LocalizationSystem* GetLocalization() const { return nullptr; }

        /** @brief Get the tween/interpolation system */
        virtual TweenSystem* GetTween() { return nullptr; }
        virtual const TweenSystem* GetTween() const { return nullptr; }

        /** @brief Get the ability system (spells, auras, procs) */
        virtual Gameplay::AbilitySystem* GetAbilities() { return nullptr; }
        virtual const Gameplay::AbilitySystem* GetAbilities() const { return nullptr; }

        /** @brief Get the destruction system for destructible objects */
        virtual DestructionSystem* GetDestruction() { return nullptr; }
        virtual const DestructionSystem* GetDestruction() const { return nullptr; }

        /** @brief Get the cinematic sequencer manager */
        virtual Cinematic::SequencerManager* GetCinematic() { return nullptr; }
        virtual const Cinematic::SequencerManager* GetCinematic() const { return nullptr; }

        /** @brief Get the VR system (requires ENABLE_VR) */
        virtual VR::VRSystem* GetVR() { return nullptr; }
        virtual const VR::VRSystem* GetVR() const { return nullptr; }

        /** @brief Get the active camera */
        virtual ::SparkEngineCamera* GetCamera() { return nullptr; }
        virtual const ::SparkEngineCamera* GetCamera() const { return nullptr; }

        /** @brief Get the weapon system (weapon definitions, fire modes, recoil) */
        virtual Gameplay::WeaponSystem* GetWeapons() { return nullptr; }
        virtual const Gameplay::WeaponSystem* GetWeapons() const { return nullptr; }

        /** @brief Get the condition system (universal gameplay conditions) */
        virtual Gameplay::ConditionSystem* GetConditions() { return nullptr; }
        virtual const Gameplay::ConditionSystem* GetConditions() const { return nullptr; }

        /** @brief Get the instance manager (encounters, lockouts) */
        virtual Gameplay::InstanceManager* GetInstances() { return nullptr; }
        virtual const Gameplay::InstanceManager* GetInstances() const { return nullptr; }

        /** @brief Get the seamless area streaming manager */
        virtual Streaming::SeamlessAreaManager* GetAreaStreaming() { return nullptr; }
        virtual const Streaming::SeamlessAreaManager* GetAreaStreaming() const { return nullptr; }

        /** @brief Get the music manager (crossfading, playlists, combat intensity) */
        virtual Audio::MusicManager* GetMusic() { return nullptr; }
        virtual const Audio::MusicManager* GetMusic() const { return nullptr; }

        /** @brief Get the virtual file system (mount-priority layered filesystem) */
        virtual VirtualFileSystem* GetVFS() { return nullptr; }
        virtual const VirtualFileSystem* GetVFS() const { return nullptr; }

        // =====================================================================
        // Engine state queries
        // =====================================================================

        /** @brief Check if the engine is running in headless/dedicated server mode */
        virtual bool IsHeadless() const { return false; }

        /** @brief Get the packed engine version (0xMMmmpp) */
        virtual uint32_t GetEngineVersion() const = 0;

        /** @brief Get the SDK ABI version */
        virtual uint32_t GetSDKVersion() const = 0;

        /**
         * @brief Get elapsed time since engine start in seconds
         * @return Total runtime in seconds, or 0.0 if not available
         */
        virtual double GetElapsedTime() const { return 0.0; }

        /**
         * @brief Get the current frame number (monotonically increasing)
         * @return Frame count since engine start, or 0 if not available
         */
        virtual uint64_t GetFrameNumber() const { return 0; }

        // =====================================================================
        // Host-owned registries (appended last to keep earlier vtable slots stable)
        // =====================================================================

        /**
         * @brief Get the host's invalid-state detector
         *
         * SparkEngineLib is linked statically into every game-module DLL, so
         * InvalidStateDetector::GetInstance() inside a module is a DLL-local copy
         * the host never ticks. Modules register rules through GetStateValidation(),
         * which needs no engine-private header; this accessor serves engine code.
         */
        virtual InvalidStateDetector* GetInvalidStateDetector() { return nullptr; }
        virtual const InvalidStateDetector* GetInvalidStateDetector() const { return nullptr; }

        /**
         * @brief Get the host's component serializer registry
         *
         * The registry the host SaveSystem consults. A module that registers a
         * serializer on its own ComponentSerializerRegistry::GetInstance() registers
         * into a DLL-local copy and its components are never saved.
         */
        virtual ComponentSerializerRegistry* GetComponentSerializers() { return nullptr; }
        virtual const ComponentSerializerRegistry* GetComponentSerializers() const { return nullptr; }

        /**
         * @brief Get the host's logger
         *
         * Routes a module's messages to the host's log sinks (log file, stderr,
         * console). Prefer the Spark::ModuleLog helpers in <Spark/ModuleLog.h>,
         * which format with std::format and do nothing when this returns nullptr.
         */
        virtual ILogger* GetLogger() { return nullptr; }

        /**
         * @brief Get the host's console command registry
         *
         * Modules register and unregister their console commands here instead of
         * including the engine-private Utils/SparkConsole.h. Every command a module
         * registers must be unregistered in its OnUnload (see <Spark/IConsole.h>).
         */
        virtual IConsole* GetConsole() { return nullptr; }

        /**
         * @brief Get the host's ECS state-invariant rule registry
         *
         * Modules add and remove their invalid-state rules here instead of including
         * the engine-private Utils/InvalidStateDetector.h. Every category a module
         * adds must be removed in its OnUnload (see <Spark/IStateValidation.h>).
         */
        virtual IStateValidation* GetStateValidation() { return nullptr; }

        /// Optional host-owned weather commands. Borrowed until context destruction; game thread only.
        /// Added in SDK 10. Existing concrete GetWeather() slots retain their original meaning.
        virtual IWeatherService* GetWeatherService() { return nullptr; }

        // SDK 12. Optional game-thread services. Reacquire after any registry change.
        virtual ISaveService* GetSaveService() { return nullptr; }
        virtual Audio::IMusicService* GetMusicService() { return nullptr; }
        virtual IDialogueService* GetDialogueService() { return nullptr; }
        virtual IDestructionService* GetDestructionService() { return nullptr; }
        virtual IReplayService* GetReplayService() { return nullptr; }
        virtual Cinematic::ISequenceService* GetSequenceService() { return nullptr; }

        /// SDK 13. Borrowed game-thread service for scene-backed public SDK templates.
        virtual ITemplateSceneService* GetTemplateSceneService() { return nullptr; }
    };

    /**
     * @brief Number of virtual functions IEngineContext declares, destructor included.
     *
     * A module calls the host's IEngineContext through this vtable, so adding,
     * removing or reordering a virtual is a binary-incompatible change: a module
     * built against the longer interface calls past the end of an older host's
     * vtable. IsSDKCompatible is exact equality and is the only thing standing
     * between the two layouts. C++ cannot count a class's virtuals at compile time,
     * so SparkSDK/Tools/sdk_abi_surface.py (ctest SparkSDKABISurface) extracts the
     * real slot order from this header and fails when this count is stale or the
     * vtable changed without a SPARK_SDK_VERSION bump re-pinned in
     * SparkSDK/ABI/sdk-abi-surface.json.
     */
    inline constexpr uint32_t EngineContextVirtualCount = 99;

    static_assert(EngineContextVirtualCount == 99 && SPARK_SDK_VERSION == 14,
                  "IEngineContext's vtable layout changed: bump SPARK_SDK_VERSION and update "
                  "EngineContextVirtualCount together, or an old host will accept a module that "
                  "calls off the end of its vtable.");

} // namespace Spark
