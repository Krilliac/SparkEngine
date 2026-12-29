/**
 * @file NativeDiagnostics.h
 * @brief Synchronous, engine-linked diagnostics and host subsystem bridges for native modules.
 */
#pragma once

#include <Spark/BehaviorTree.h>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <type_traits>
#include <stdexcept>
#include <vector>

class World;
class AngelScriptEngine;
class AudioEngine;

namespace Spark
{
    class IEngineContext;
    class ISaveService;
    class IDialogueService;
    class IDestructionService;
    class SaveSystem;
    class LocalizationSystem;
    class CoroutineScheduler;
    class ComponentSerializerRegistry;
    class DialogueSystem;

    namespace Audio
    {
        class IMusicService;
    }

    namespace AI
    {
        class AISystem;
    }

    namespace Animation
    {
        class AnimationManager;
    }

    namespace Gameplay
    {
        class AbilitySystem;
    }

    namespace UI
    {
        class UISystem;
    }

    struct NativeHotReloadStats
    {
        std::size_t instances = 0;
        std::size_t carried = 0;
        std::size_t defaulted = 0;
        std::size_t dropped = 0;
        std::vector<std::string> notes;
    };

    struct NativeQuestObjective
    {
        std::string description;
        uint8_t type = 5;
        uint32_t targetId = 0;
        uint32_t requiredCount = 1;
        uint32_t currentCount = 0;
    };

    struct NativeQuestDefinition
    {
        uint32_t questId = 0;
        std::string name;
        std::string description;
        std::vector<NativeQuestObjective> objectives;
        uint32_t requiredLevel = 1;
        uint32_t xpReward = 0;
        std::vector<std::pair<uint32_t, uint32_t>> itemRewards;
        uint32_t prerequisiteQuestId = 0;
    };

    struct NativeQuestProgress
    {
        uint32_t questId = 0;
        uint8_t state = 0;
        std::vector<uint32_t> objectiveCounts;
    };

    struct NativeNavMesh;
    struct NativeAnimStateMachine;
    struct NativeUiHudPanel;

    /// One static instance per protected call site. Registration, execution and
    /// generation verification are performed by the engine's integrity system.
    class NativeBranchGuard
    {
      public:
        explicit NativeBranchGuard(const char* name);

        template <class Action> void Run(Action action) const
        {
            const auto generation = RecordExecution();
            action();
            VerifyExecution(generation);
        }

      private:
        std::uint64_t RecordExecution() const;
        void VerifyExecution(std::uint64_t generation) const;
        const std::uint64_t m_id;
    };

    using NativeDbValue = std::variant<std::monostate, int64_t, double, std::string, std::vector<uint8_t>>;

    struct NativeDbRow
    {
        std::vector<NativeDbValue> columns;
        int64_t GetInt(std::size_t col) const { return std::get<int64_t>(columns.at(col)); }
        double GetDouble(std::size_t col) const { return std::get<double>(columns.at(col)); }
        const std::string& GetString(std::size_t col) const { return std::get<std::string>(columns.at(col)); }
        bool IsNull(std::size_t col) const { return std::holds_alternative<std::monostate>(columns.at(col)); }
    };

    struct NativeDbQueryResult
    {
        bool success = false;
        std::string errorMessage;
        std::vector<NativeDbRow> rows;
        int affectedRows = 0;
        int64_t lastInsertId = 0;
        bool HasRows() const { return !rows.empty(); }
        std::size_t RowCount() const { return rows.size(); }
    };

    struct NativeDbTransaction
    {
        std::vector<std::pair<uint32_t, std::vector<NativeDbValue>>> queries;
        void Append(uint32_t stmtId, std::vector<NativeDbValue> params = {})
        {
            queries.emplace_back(stmtId, std::move(params));
        }
        std::size_t Size() const { return queries.size(); }
    };

    struct NativeAsyncDatabase;
    struct NativeWorldOriginSystem;

    struct NativeWorldOriginStats
    {
        uint32_t totalRebases = 0;
        float accumulatedOffset[3]{0.0f, 0.0f, 0.0f};
        float currentDistanceFromOrigin = 0.0f;
        float maxDistanceObserved = 0.0f;
        float rebasingThreshold = 5000.0f;
        bool enabled = true;
    };

    using NativeWorldLifetimeToken = std::shared_ptr<void>;
    using NativeConsoleCommandFn = std::string (*)(const std::vector<std::string>& args, void* userData);
    using NativeDbCallbackFn = void (*)(const NativeDbQueryResult& result, void* userData);

    class NativeDiagnostics
    {
      public:
        /// The engine's fault policy decides whether to execute this update.
        /// The callable is borrowed only during the call and is never allocated.
        template <class Action> static void GuardedUpdate(const char* name, Action action)
        {
            RunGuarded(name, [](void* arg) { (*static_cast<Action*>(arg))(); }, &action);
        }

        /// Report an exception with the module call site and a stack trace.
        /// Unlike GuardedUpdate this does not change the retry counter.
        template <class Action>
        static void CatchAll(const char* category, Action action,
                             std::source_location site = std::source_location::current())
        {
            try
            {
                action();
            }
            catch (const std::exception& error)
            {
                ReportException(category, error.what(), site);
            }
            catch (...)
            {
                ReportException(category, nullptr, site);
            }
        }

        static bool CheckIndex(const char* expression, std::size_t index, std::size_t size,
                               std::source_location site = std::source_location::current());
        static std::uint64_t FaultCount();

        // --- Runtime package & content-root helpers ---
        static std::string GetExecutableDirectoryUtf8();
        static std::vector<std::string> ResolveContentRootsUtf8(std::string_view relativeSubdir,
                                                                std::string_view executableDirUtf8,
                                                                std::string_view workingDirUtf8);

        // --- Context-polymorphic host service resolvers (supports both SDK services and legacy test stubs) ---
        static ISaveService* ResolveSaveService(IEngineContext* context);
        static Audio::IMusicService* ResolveMusicService(IEngineContext* context);
        static IDialogueService* ResolveDialogueService(IEngineContext* context);
        static DialogueSystem* ResolveNativeDialogue(IEngineContext* context);

        // --- AngelScript & AudioEngine bridges ---
        static void BindScriptWorld(::World* world, const void* owner);
        static bool CompileAndCheckScriptClass(::AngelScriptEngine& engine, std::string_view moduleName,
                                               std::string_view source, std::string_view className,
                                               std::string& outError);
        static bool AttachEntityScript(::World& world, ::AngelScriptEngine& engine, uint32_t entityId,
                                       std::string_view className, std::string_view moduleName,
                                       std::string_view boundSource, std::string& outError);
        static void DetachEntityScript(::World& world, ::AngelScriptEngine& engine, uint32_t entityId);
        static bool GetEntityScriptBinding(const ::World& world, uint32_t entityId, std::string& outClassName,
                                           std::string& outModuleName, bool& outEnabled);
        static bool SetEntityScriptEnabled(::World& world, uint32_t entityId, bool enabled);
        static bool HotReloadScriptModule(::AngelScriptEngine& engine, std::string_view moduleName,
                                          std::string_view boundSource, NativeHotReloadStats& outStats,
                                          std::string& outError);
        static bool AudioLoadSound(::AudioEngine* audio, std::string_view name, std::string_view filePathUtf8);
        static void AudioUnloadSound(::AudioEngine* audio, std::string_view name);

        // --- ECS World entity bridges ---
        static uint32_t WorldCreateEntity(::World& world, std::string_view name);
        static bool WorldIsEntityValid(const ::World& world, uint32_t entityId);
        static void WorldDestroyEntity(::World& world, uint32_t entityId);
        static std::string WorldGetEntityName(const ::World& world, uint32_t entityId);
        static void WorldSetTransform(::World& world, uint32_t entityId, const float pos[3], const float rotDeg[3],
                                      const float scale[3]);
        static bool WorldGetTransform(const ::World& world, uint32_t entityId, float outPos[3], float outRotDeg[3],
                                      float outScale[3]);
        static void WorldSetMesh(::World& world, uint32_t entityId, std::string_view meshPath, float emissive = 0.0f,
                                 bool visible = true);
        static void WorldSetMeshTint(::World& world, uint32_t entityId, float r, float g, float b, float a);
        static std::string WorldGetMeshPath(const ::World& world, uint32_t entityId);
        static bool WorldIsMeshVisible(const ::World& world, uint32_t entityId);
        static void WorldSetHealth(::World& world, uint32_t entityId, float health, float maxHealth,
                                   bool markDeathProcessed = false);
        static bool WorldGetHealth(const ::World& world, uint32_t entityId, float& outHealth, float& outMaxHealth,
                                   bool& outIsDead);
        static void WorldSetAnimationClips(::World& world, uint32_t entityId, const char* const* clipNames,
                                           std::size_t count);
        static bool WorldGetAnimationState(const ::World& world, uint32_t entityId, std::string& outCurrentAnim,
                                           bool& outPlaying);
        static void WorldAddTag(::World& world, uint32_t entityId, std::string_view tag);
        static bool WorldHasTag(const ::World& world, uint32_t entityId, std::string_view tag);
        static std::vector<uint32_t> WorldFindEntitiesByTag(const ::World& world, std::string_view tag);
        static std::vector<uint32_t> WorldFindEntitiesByNamePrefix(const ::World& world, std::string_view prefix);
        static uint32_t WorldEnsureMainCamera(::World& world, std::string_view name, const float pos[3],
                                              const float rotDeg[3], float fovDeg, float nearPlane, float farPlane);
        static std::vector<uint32_t> WorldGetCameraEntities(const ::World& world);

        // --- Localization, Save/Serializer & Coroutine bridges ---
        static bool ValidateStringTableKeys(std::string_view filePathUtf8, const char* const* requiredKeys,
                                            std::size_t keyCount, std::string& outMissingKey);
        static bool LocalizationLoadLanguage(LocalizationSystem& loc, std::string_view langCode,
                                             std::string_view filePathUtf8);
        static void LocalizationSetFallbackLanguage(LocalizationSystem& loc, std::string_view langCode);
        static bool LocalizationSetCurrentLanguage(LocalizationSystem& loc, std::string_view langCode);
        static std::string LocalizationGetCurrentLanguage(const LocalizationSystem& loc);
        static std::vector<std::string> LocalizationGetAvailableLanguages(const LocalizationSystem& loc);
        static std::string LocalizationGetString(const LocalizationSystem& loc, std::string_view key);
        static bool RegisterTagComponentSerializer(ComponentSerializerRegistry* registry);
        static void UnregisterTagComponentSerializer(ComponentSerializerRegistry* registry);
        static bool SaveSystemQuickSave(SaveSystem* saves, ::World& world);
        static bool SaveSystemQuickLoad(SaveSystem* saves, ::World& world);

        using CoroutineStepFn = void (*)(void* userData);
        using CoroutineGenerationFn = void (*)(uint64_t generation, void* userData);
        static bool IsCoroutineRunning(const CoroutineScheduler* scheduler, std::string_view name);
        static void StopCoroutine(CoroutineScheduler* scheduler, std::string_view name);
        static bool StartDelayedGenerationCallback(CoroutineScheduler* scheduler, std::string_view name,
                                                   float delaySeconds, uint64_t generation, CoroutineGenerationFn step,
                                                   void* userData);
        static bool StartChainedShowcaseCoroutine(CoroutineScheduler* scheduler, std::string_view name,
                                                  CoroutineStepFn step0, float delay1Seconds, CoroutineStepFn step1,
                                                  float delay2Seconds, CoroutineStepFn step2, void* userData);

        // --- Seamless Area Streaming & AI Behavior Tree bridges ---
        static bool StreamingRegisterArea(IEngineContext* context, uint32_t areaId, std::string_view areaName,
                                          const float boundsMin[3], const float boundsMax[3], int priority,
                                          const char* const* meshPaths, std::size_t meshCount,
                                          const char* const* texturePaths, std::size_t textureCount,
                                          const char* const* audioPaths, std::size_t audioCount);
        static void StreamingUnregisterArea(IEngineContext* context, uint32_t areaId);
        static void StreamingTickFallback(IEngineContext* context, float deltaTime);
        static bool RegisterCustomBehaviorTree(AI::AISystem* ai, std::string_view name,
                                               std::unique_ptr<AI::BehaviorTree> tree);
        static bool RegisterCombatBehaviorTree(AI::AISystem* ai, std::string_view name,
                                               const AI::AIAgentConfig& config);
        static bool RegisterPatrolBehaviorTree(AI::AISystem* ai, std::string_view name, const float (*waypoints)[3],
                                               std::size_t count);
        static bool RegisterGuardBehaviorTree(AI::AISystem* ai, std::string_view name, const float guardPos[3],
                                              float guardRadius);
        static bool RegisterFleeBehaviorTree(AI::AISystem* ai, std::string_view name, float fleeDistance);
        static void UnregisterBehaviorTree(AI::AISystem* ai, std::string_view name);

        using DestructionCallbackFn = void (*)(uint32_t entityId, std::string_view patternName, const float position[3],
                                               void* userData);
        static void DestructionSetCallback(IDestructionService* service, const void* owner,
                                           DestructionCallbackFn callback, void* userData);

        // --- NavMesh, Quest & Dialogue bridges ---
        static NativeNavMesh* BuildNavMesh(const float (*vertices)[3], std::size_t vertexCount, const uint32_t* indices,
                                           std::size_t indexCount, float cellSize, float cellHeight, float edgeMaxLen,
                                           float detailSampleDist, std::size_t& outTriangleCount);
        static void DestroyNavMesh(NativeNavMesh* handle);
        static bool NavMeshFindNearestPoint(const NativeNavMesh* handle, const float point[3], float searchRadius,
                                            float outPoint[3]);
        static bool NavMeshFindPath(const NativeNavMesh* handle, const float start[3], const float end[3],
                                    std::vector<float>& outWaypointXYZ);

        using QuestCanStartFn = bool (*)(uint32_t entityId, const NativeQuestDefinition& def, void* userData);
        using QuestLifecycleFn = void (*)(uint32_t entityId, const NativeQuestDefinition& def, void* userData);
        using QuestObjectiveFn = void (*)(uint32_t entityId, uint32_t questId, const NativeQuestObjective& obj,
                                          void* userData);
        static void QuestSetPolicy(const void* owner, QuestCanStartFn canStart, QuestLifecycleFn onStarted,
                                   QuestObjectiveFn onProgress, QuestLifecycleFn onCompleted, void* userData);
        static bool QuestIsPolicyOwnedBy(const void* owner);
        static void QuestRegister(const NativeQuestDefinition& def);
        static bool QuestGetDefinition(uint32_t questId, NativeQuestDefinition& outDef);
        static bool QuestStart(uint32_t entityId, uint32_t questId);
        static bool QuestAbandon(uint32_t entityId, uint32_t questId);
        static uint8_t QuestGetState(uint32_t entityId, uint32_t questId);
        static void QuestReportProgress(uint32_t entityId, uint8_t objectiveType, uint32_t targetId, uint32_t count);
        static bool QuestIsComplete(uint32_t entityId, uint32_t questId);
        static bool QuestComplete(uint32_t entityId, uint32_t questId);
        static std::vector<uint32_t> QuestGetActive(uint32_t entityId);
        static std::vector<uint32_t> QuestGetCompleted(uint32_t entityId);
        static std::vector<NativeQuestProgress> QuestCaptureEntityState(uint32_t entityId);
        static bool QuestValidateEntityState(const std::vector<NativeQuestProgress>& snapshot);
        static bool QuestRestoreEntityState(uint32_t entityId, const std::vector<NativeQuestProgress>& snapshot);
        static void QuestClearEntityState(uint32_t entityId);
        static std::string QuestGetConsoleStatus();

        using DialogueConditionFn = bool (*)(std::string_view param, void* userData);
        using DialogueActionFn = void (*)(std::string_view payload, void* userData);
        static void DialogueRegisterCondition(DialogueSystem* dlg, std::string_view name, DialogueConditionFn fn,
                                              void* userData, const void* owner);
        static void DialogueRegisterEventAction(DialogueSystem* dlg, std::string_view name, DialogueActionFn fn,
                                                void* userData, const void* owner);
        static std::string DialogueGetVariable(const DialogueSystem* dlg, std::string_view key);
        static void DialogueCleanupModule(DialogueSystem* dlg, std::string_view treeId, const void* owner);

        // --- ARPG Ability, Animation State Machine & Runtime UI HUD bridges ---
        static void RegisterArpgDefaultAbilities(Gameplay::AbilitySystem& abilities);
        static NativeAnimStateMachine* CreateHeroAnimStateMachine(Animation::AnimationManager* animMgr,
                                                                  float attackDuration, float castDuration);
        static void ForceHeroAnimState(NativeAnimStateMachine* sm, std::string_view stateName);
        static void UpdateHeroAnimStateMachine(NativeAnimStateMachine* sm, float deltaTime);
        static std::string GetHeroAnimCurrentState(const NativeAnimStateMachine* sm);
        static void DestroyHeroAnimStateMachine(NativeAnimStateMachine* sm);

        static NativeUiHudPanel* CreateHudPanel(UI::UISystem* ui, std::string_view panelName, float x, float y, float w,
                                                float h, const char* const* labelNames, std::size_t labelCount,
                                                const char* const* barNames, std::size_t barCount);
        static void UpdateHudPanel(NativeUiHudPanel* hud, const std::string* labelTexts, std::size_t labelCount,
                                   const float* barFractions, std::size_t barCount);
        static void DestroyHudPanel(UI::UISystem* ui, NativeUiHudPanel* hud);

        // --- Crypto (libsodium-backed), SecureRandom & PasswordHash bridges ---
        static bool CryptoSha256(const uint8_t* data, std::size_t len, uint8_t outDigest[32]);
        static bool CryptoHmacSha256(const uint8_t* key, std::size_t keyLen, const uint8_t* data, std::size_t dataLen,
                                     uint8_t outDigest[32]);
        static bool CryptoPbkdf2HmacSha256(const uint8_t* password, std::size_t passwordLen, const uint8_t* salt,
                                           std::size_t saltLen, uint32_t iterations, uint8_t* outDerivedKey,
                                           std::size_t dkLen);
        static void SecureRandomFill(void* buffer, std::size_t size);
        static std::string SecureRandomHexToken(std::size_t byteCount);
        static std::string PasswordHashCreate(std::string_view password);
        static bool PasswordHashVerify(std::string_view password, std::string_view encodedHash);

        /// Pump callbacks on the game thread. Destroying the handle cancels pending
        /// callback delivery. Close and drain before unloading a callback provider.
        static NativeAsyncDatabase* DbCreate();
        static void DbDestroy(NativeAsyncDatabase* db);
        static bool DbOpen(NativeAsyncDatabase* db, std::string_view connectionString, std::size_t poolSize = 2);
        static void DbClose(NativeAsyncDatabase* db);
        static void DbDrain(NativeAsyncDatabase* db);
        static void DbProcessCallbacks(NativeAsyncDatabase* db);
        static int DbGetPendingWrites(const NativeAsyncDatabase* db);
        static void DbPrepareStatement(NativeAsyncDatabase* db, uint32_t stmtId, std::string_view sql);
        static NativeDbQueryResult DbSyncQuery(NativeAsyncDatabase* db, uint32_t stmtId,
                                               const std::vector<NativeDbValue>& params = {});
        static void DbAsyncQuery(NativeAsyncDatabase* db, uint32_t stmtId, const std::vector<NativeDbValue>& params,
                                 NativeDbCallbackFn callback = nullptr, void* userData = nullptr);
        static bool DbSyncTransaction(NativeAsyncDatabase* db, const NativeDbTransaction& tx);
        static void DbAsyncTransaction(NativeAsyncDatabase* db, const NativeDbTransaction& tx,
                                       NativeDbCallbackFn callback = nullptr, void* userData = nullptr);

        /// Borrowed pooled audio sources expire on reuse or engine destruction.
        /// Check the expected sound before adjusting a long-running ambience voice.
        static void* AudioPlaySound(::AudioEngine* audio, std::string_view name, float volume = 1.0f,
                                    float pitch = 1.0f, bool loop = false);
        static void* AudioPlaySound3D(::AudioEngine* audio, std::string_view name, const float position[3],
                                      float volume = 1.0f, float pitch = 1.0f, bool loop = false);
        static void AudioStopSound(::AudioEngine* audio, void* sourceHandle);
        static bool AudioIsSourcePlayingForSound(const ::AudioEngine* audio, const void* sourceHandle,
                                                 std::string_view soundName, bool requireLooping = false);
        static void AudioSetSourceVolume(::AudioEngine* audio, void* sourceHandle, float requestedVolume);
        static void AudioSetSourceEffectiveVolume(void* sourceHandle, float finalVolume);
        static bool AudioHasSound(const ::AudioEngine* audio, std::string_view name);
        static float AudioGetMasterVolume(const ::AudioEngine* audio);
        static float AudioGetSFXVolume(const ::AudioEngine* audio);

        // --- ProjectAssetPath & Module Content-Root bridges ---
        static std::string ResolveModuleProjectRootUtf8(std::string_view workingDirUtf8,
                                                        std::string_view executableDirUtf8);
        static bool ResolveConfinedProjectAssetPath(std::string_view projectRootUtf8, std::string_view declaredPathUtf8,
                                                    std::string& outNativePathUtf8, std::string& outVirtualPathUtf8);

        /// Register and unregister on the game thread with the same owner identity.
        /// The host console redacts sensitive arguments. An injected IConsole
        /// controls its own history and logging.
        static void ConsoleRegisterCommand(IEngineContext* context, std::string_view name, NativeConsoleCommandFn fn,
                                           void* userData, std::string_view description = "",
                                           std::string_view category = "Game", std::string_view usage = "",
                                           bool sensitive = false, const void* owner = nullptr);
        static void ConsoleUnregisterCommand(IEngineContext* context, std::string_view name,
                                             const void* owner = nullptr);
        static bool ConsoleHasCommand(IEngineContext* context, std::string_view name);
        static void ConsoleLogInfo(IEngineContext* context, std::string_view message);
        static void ConsoleLogWarning(IEngineContext* context, std::string_view message);
        static void ConsoleLogError(IEngineContext* context, std::string_view message);

        // --- TimeOfDaySystem & WorldOriginSystem bridges ---
        static void TimeOfDayGetSunState(IEngineContext* context, float& outHour, float outSunDir[3],
                                         float outSunColor[3], float& outSunIntensity);
        static void TimeOfDaySetState(IEngineContext* context, float hour, float timeScale, bool paused);
        static void TimeOfDayTick(IEngineContext* context, float deltaTime);

        static NativeWorldOriginSystem* WorldOriginCreate();
        static void WorldOriginDestroy(NativeWorldOriginSystem* handle);
        static void WorldOriginSetEnabled(NativeWorldOriginSystem* handle, bool enabled);
        static void WorldOriginSetThreshold(NativeWorldOriginSystem* handle, float threshold);
        static bool WorldOriginUpdate(NativeWorldOriginSystem* handle, ::World& world, const float referencePos[3]);
        static NativeWorldOriginStats WorldOriginGetStats(const NativeWorldOriginSystem* handle);

        // --- Extended ECS World, Showcase Lifetime Probe & Custom POD Component bridges ---
        static NativeWorldLifetimeToken WorldCreateLifetimeToken(const std::shared_ptr<bool>& aliveFlag);
        static void WorldAttachOwnerProbe(::World& world, uint32_t entityId, uint64_t ownerNonce,
                                          const NativeWorldLifetimeToken& token);
        static bool WorldIsOwnedByNonce(const ::World& world, uint32_t entityId, uint64_t ownerNonce);
        static bool WorldDestroyOwnedByNonce(::World& world, uint32_t entityId, uint64_t ownerNonce);
        static bool WorldHasForeignMainCamera(const ::World& world, uint64_t ignoreOwnerNonce);
        static uint32_t WorldCreateCameraEntity(::World& world, std::string_view name, const float pos[3],
                                                const float rotDeg[3], float fovDeg, float nearPlane, float farPlane,
                                                bool isMainCamera);
        static bool WorldHasCamera(const ::World& world, uint32_t entityId);
        static bool WorldHasTransform(const ::World& world, uint32_t entityId);
        static bool WorldHasMesh(const ::World& world, uint32_t entityId);
        static void WorldSetMeshProperties(::World& world, uint32_t entityId, std::string_view meshPath,
                                           std::string_view materialPath, const float baseColorTint[4], float emissive,
                                           bool visible, bool castShadows);
        static bool WorldGetMeshProperties(const ::World& world, uint32_t entityId, std::string& outMeshPath,
                                           std::string& outMaterialPath, float outBaseColorTint[4], float& outEmissive,
                                           bool& outVisible, bool& outCastShadows);
        static void WorldSetMeshVisible(::World& world, uint32_t entityId, bool visible);
        static void WorldSetMeshEmissive(::World& world, uint32_t entityId, float emissive);
        static void WorldRemoveMesh(::World& world, uint32_t entityId);
        static std::vector<uint32_t> WorldGetMeshEntities(const ::World& world);
        static void WorldSetParent(::World& world, uint32_t childId, uint32_t parentId);
        static bool WorldGetWorldMatrix(::World& world, uint32_t entityId, float outRowMajor4x4[16]);
        static void WorldSetActive(::World& world, uint32_t entityId, bool active);
        static bool WorldIsActive(const ::World& world, uint32_t entityId);
        static void WorldSetNetworkIdentity(::World& world, uint32_t entityId, uint32_t networkId,
                                            uint32_t ownerClientId, bool isLocalAuthority,
                                            bool replicateTransform = true, bool replicateHealth = true);
        static bool WorldGetNetworkIdentity(const ::World& world, uint32_t entityId, uint32_t& outNetworkId,
                                            uint32_t& outOwnerClientId, bool& outIsLocalAuthority);
        static std::vector<uint32_t> WorldGetHealthEntities(const ::World& world);
        static std::vector<uint32_t> WorldGetReplicatedHealthEntities(const ::World& world);

        /// Slots are zeroed on creation. Pointers remain stable until removal,
        /// entity destruction or world teardown. Mismatched sizes return null.
        static void* WorldEnsureCustomPodPtr(::World& world, uint32_t entityId, std::string_view typeKey,
                                             std::size_t sizeBytes);
        static void* WorldTryGetCustomPodPtr(::World& world, uint32_t entityId, std::string_view typeKey,
                                             std::size_t sizeBytes);
        static const void* WorldTryGetCustomPodConstPtr(const ::World& world, uint32_t entityId,
                                                        std::string_view typeKey, std::size_t sizeBytes);
        static bool WorldHasCustomPod(const ::World& world, uint32_t entityId, std::string_view typeKey,
                                      std::size_t sizeBytes);
        static void WorldRemoveCustomPod(::World& world, uint32_t entityId, std::string_view typeKey);

        template <class T>
        static T& WorldEnsureCustomComponent(::World& world, uint32_t entityId, std::string_view typeKey,
                                             const T& initial = T{})
        {
            static_assert(std::is_trivially_copyable_v<T>);
            static_assert(alignof(T) <= alignof(std::max_align_t));
            if (void* existing = WorldTryGetCustomPodPtr(world, entityId, typeKey, sizeof(T)))
                return *static_cast<T*>(existing);
            void* slot = WorldEnsureCustomPodPtr(world, entityId, typeKey, sizeof(T));
            if (!slot)
                throw std::invalid_argument("Invalid entity or incompatible custom component size");
            T* typed = static_cast<T*>(slot);
            *typed = initial;
            return *typed;
        }

        template <class T>
        static T* WorldTryGetCustomComponent(::World& world, uint32_t entityId, std::string_view typeKey)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            static_assert(alignof(T) <= alignof(std::max_align_t));
            return static_cast<T*>(WorldTryGetCustomPodPtr(world, entityId, typeKey, sizeof(T)));
        }

        template <class T>
        static const T* WorldTryGetCustomComponent(const ::World& world, uint32_t entityId, std::string_view typeKey)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            static_assert(alignof(T) <= alignof(std::max_align_t));
            return static_cast<const T*>(WorldTryGetCustomPodConstPtr(world, entityId, typeKey, sizeof(T)));
        }

        template <class T>
        static bool WorldHasCustomComponent(const ::World& world, uint32_t entityId, std::string_view typeKey)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            static_assert(alignof(T) <= alignof(std::max_align_t));
            return WorldHasCustomPod(world, entityId, typeKey, sizeof(T));
        }

      private:
        static void RunGuarded(const char* name, void (*invoke)(void*), void* argument);
        static void ReportException(const char* category, const char* error, std::source_location site);
    };
} // namespace Spark
