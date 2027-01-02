/**
 * @file EngineSdkDiagnostics.cpp
 * @brief Bind public native module calls to engine diagnostics and gameplay services.
 */
#include <Spark/NativeDiagnostics.h>
#include <Spark/SparkExport.h>
#include "Core/FaultIsolation.h"
#include "Core/EngineSdkConsole.h"
#include "Utils/PasswordHash.h"
#include "Utils/SecureRandom.h"
#include "Utils/SparkConsole.h"
#include <Spark/SecureMemory.h>
#include <Spark/ScopeGuard.h>
#include <sodium.h>
#include <cstring>
#include <new>
#include "Engine/Security/MemoryIntegrity.h"
#include "Utils/SparkError.h"
#include <Spark/IEngineContext.h>
#include "Core/RuntimePackage.h"
#include "Audio/AudioEngine.h"
#include "Audio/MusicManager.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/AI/NavMesh.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/Gameplay/AbilitySystem.h"
#include "Engine/Gameplay/QuestSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/Scripting/AngelScriptEngine.h"
#include "Engine/Streaming/SceneManifest.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
#include "Engine/UI/UISystem.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Spark
{
    NativeBranchGuard::NativeBranchGuard(const char* name) : m_id(FNV1a64(name))
    {
        Security::MemoryIntegritySystem::GetInstance().RegisterBranchGuard(m_id, name);
    }

    std::uint64_t NativeBranchGuard::RecordExecution() const
    {
        return Security::MemoryIntegritySystem::GetInstance().RecordBranchExecution(m_id, 1);
    }

    void NativeBranchGuard::VerifyExecution(std::uint64_t generation) const
    {
        Security::MemoryIntegritySystem::GetInstance().VerifyBranchExecuted(m_id, generation);
    }

    void NativeDiagnostics::RunGuarded(const char* name, void (*invoke)(void*), void* argument)
    {
        SPARK_GUARDED_UPDATE(name, "Module", { invoke(argument); });
    }

    void NativeDiagnostics::ReportException(const char* category, const char* error, std::source_location site)
    {
        const int line = static_cast<int>(site.line());
        if (error)
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "EXCEPTION CAUGHT: %s", error);
        }
        else
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "UNKNOWN EXCEPTION CAUGHT");
        }
        const auto trace = StackTrace::Capture(1).ToString("    ");
        if (!trace.empty())
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "Exception Stack Trace:\n%s", trace.c_str());
        }
    }

    bool NativeDiagnostics::CheckIndex(const char* expression, std::size_t index, std::size_t size,
                                       std::source_location site)
    {
        return index < size ||
               SparkError::BoundsCheckFailed(expression, static_cast<long long>(index), static_cast<long long>(size),
                                             site.file_name(), static_cast<int>(site.line()), site.function_name());
    }

    std::uint64_t NativeDiagnostics::FaultCount()
    {
        std::uint64_t total = 0;
        for (const auto& entry : SubsystemFaultIsolator::GetInstance().GetRecordsSnapshot())
        {
            total += entry.second.faultCount;
        }
        return total;
    }

    namespace
    {
        std::filesystem::path Utf8Path(std::string_view text)
        {
            return {std::u8string(text.begin(), text.end())};
        }

        std::string PathText(const std::filesystem::path& path)
        {
            auto text = path.u8string();
            return {reinterpret_cast<const char*>(text.data()), text.size()};
        }

        template <class T> const T* ReadComponent(const ::World& world, uint32_t id)
        {
            const auto entity = static_cast<EntityID>(id);
            return world.GetRegistry().valid(entity) ? world.GetComponent<T>(entity) : nullptr;
        }

        template <class T> T* EnsureComponent(::World& world, uint32_t id)
        {
            const auto entity = static_cast<EntityID>(id);
            if (!world.GetRegistry().valid(entity))
            {
                return nullptr;
            }
            if (auto* c = world.GetComponent<T>(entity))
            {
                return c;
            }
            return &world.AddComponent<T>(entity);
        }

        bool FinitePoint(const float* point)
        {
            return point && std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]);
        }

        DirectX::XMFLOAT3 Point(const float* p)
        {
            return {p[0], p[1], p[2]};
        }

        void CopyPoint(const DirectX::XMFLOAT3& point, float* out)
        {
            if (!out)
            {
                return;
            }
            out[0] = point.x;
            out[1] = point.y;
            out[2] = point.z;
        }

    } // namespace

    std::string NativeDiagnostics::GetExecutableDirectoryUtf8()
    {
        return PathText(RuntimePackage::GetExecutableDirectory());
    }

    std::vector<std::string> NativeDiagnostics::ResolveContentRootsUtf8(std::string_view relativeSubdir,
                                                                        std::string_view executableDirUtf8,
                                                                        std::string_view workingDirUtf8)
    {
        std::vector<std::string> result;
        for (const auto& root : RuntimePackage::ResolveContentRoots(
                 Utf8Path(relativeSubdir), Utf8Path(executableDirUtf8), Utf8Path(workingDirUtf8)))
        {
            result.push_back(PathText(root));
        }
        return result;
    }

    ISaveService* NativeDiagnostics::ResolveSaveService(IEngineContext* context)
    {
        if (!context)
        {
            return nullptr;
        }
        if (auto* service = context->GetSaveService())
        {
            return service;
        }
        return context->GetSaveSystem();
    }

    Audio::IMusicService* NativeDiagnostics::ResolveMusicService(IEngineContext* context)
    {
        if (!context)
        {
            return nullptr;
        }
        if (auto* service = context->GetMusicService())
        {
            return service;
        }
        return context->GetMusic();
    }

    IDialogueService* NativeDiagnostics::ResolveDialogueService(IEngineContext* context)
    {
        if (!context)
        {
            return nullptr;
        }
        if (auto* service = context->GetDialogueService())
        {
            return service;
        }
        return context->GetDialogue();
    }

    void NativeDiagnostics::BindScriptWorld(::World* world, const void* owner)
    {
        AngelScriptEngine::BindWorld(world, owner);
    }

    bool NativeDiagnostics::CompileAndCheckScriptClass(::AngelScriptEngine& engine, std::string_view moduleName,
                                                       std::string_view source, std::string_view className,
                                                       std::string& outError)
    {
        outError.clear();
        const std::string module(moduleName);
        if (!engine.CompileScriptFromString(std::string(source), module))
        {
            outError = engine.GetLastError();
            return false;
        }

        if (!engine.HasScriptClass(module, std::string(className)))
        {
            outError = module + ": does not declare class " + std::string(className);
            return false;
        }

        return true;
    }

    bool NativeDiagnostics::AttachEntityScript(::World& world, ::AngelScriptEngine& engine, uint32_t entityId,
                                               std::string_view className, std::string_view moduleName,
                                               std::string_view boundSource, std::string& outError)
    {
        const auto entity = static_cast<EntityID>(entityId);
        if (!WorldIsEntityValid(world, entityId) || world.HasComponent<Script>(entity))
        {
            outError = "Invalid entity or script already attached";
            return false;
        }

        if (!CompileAndCheckScriptClass(engine, moduleName, boundSource, className, outError))
        {
            return false;
        }
        auto& script = world.AddComponent<Script>(entity);
        script.className = className;
        script.moduleName = moduleName;
        if (engine.AttachScript(entity, std::string(className), std::string(moduleName)))
        {
            return true;
        }
        outError = engine.GetLastError();
        DetachEntityScript(world, engine, entityId);
        return false;
    }

    void NativeDiagnostics::DetachEntityScript(::World& world, ::AngelScriptEngine& engine, uint32_t entityId)
    {
        const auto entity = static_cast<EntityID>(entityId);
        engine.DetachScript(entity);
        if (ReadComponent<Script>(world, entityId))
        {
            world.RemoveComponent<Script>(entity);
        }
    }

    bool NativeDiagnostics::GetEntityScriptBinding(const ::World& world, uint32_t entityId, std::string& outClassName,
                                                   std::string& outModuleName, bool& outEnabled)
    {
        const auto* script = ReadComponent<Script>(world, entityId);
        if (!script)
        {
            return false;
        }
        outClassName = script->className;
        outModuleName = script->moduleName;
        outEnabled = script->enabled;
        return true;
    }

    bool NativeDiagnostics::SetEntityScriptEnabled(::World& world, uint32_t entityId, bool enabled)
    {
        if (!WorldIsEntityValid(world, entityId))
        {
            return false;
        }
        auto* script = world.GetComponent<Script>(static_cast<EntityID>(entityId));
        if (!script)
        {
            return false;
        }
        script->enabled = enabled;
        return true;
    }

    bool NativeDiagnostics::HotReloadScriptModule(::AngelScriptEngine& engine, std::string_view moduleName,
                                                  std::string_view boundSource, NativeHotReloadStats& outStats,
                                                  std::string& outError)
    {
        const bool ok = engine.HotReloadModuleFromSource(std::string(moduleName), std::string(boundSource));
        const auto& r = engine.GetLastHotReloadReport();
        outStats = {r.instances, r.carried, r.defaulted, r.dropped, r.notes};
        outError = ok ? std::string{} : engine.GetLastError();
        return ok;
    }

    bool NativeDiagnostics::AudioLoadSound(::AudioEngine* audio, std::string_view name, std::string_view filePathUtf8)
    {
        if (!audio || name.empty() || name.contains('\0') || filePathUtf8.empty() || filePathUtf8.contains('\0'))
        {
            return false;
        }
        try
        {
            return SUCCEEDED(audio->LoadSound(std::string(name), Utf8Path(filePathUtf8).wstring()));
        }
        catch (const std::system_error&)
        {
            return false;
        }
    }

    void NativeDiagnostics::AudioUnloadSound(::AudioEngine* audio, std::string_view name)
    {
        if (audio && !name.empty() && !name.contains('\0'))
        {
            audio->UnloadSound(std::string(name));
        }
    }

    uint32_t NativeDiagnostics::WorldCreateEntity(::World& world, std::string_view name)
    {
        return static_cast<uint32_t>(world.CreateEntity(std::string(name)));
    }

    bool NativeDiagnostics::WorldIsEntityValid(const ::World& world, uint32_t entityId)
    {
        return world.GetRegistry().valid(static_cast<EntityID>(entityId));
    }

    void NativeDiagnostics::WorldDestroyEntity(::World& world, uint32_t entityId)
    {
        if (WorldIsEntityValid(world, entityId))
        {
            world.DestroyEntity(static_cast<EntityID>(entityId));
        }
    }

    std::string NativeDiagnostics::WorldGetEntityName(const ::World& world, uint32_t entityId)
    {
        const auto* c = ReadComponent<NameComponent>(world, entityId);
        return c ? c->name : std::string{};
    }

    void NativeDiagnostics::WorldSetTransform(::World& world, uint32_t entityId, const float pos[3],
                                              const float rotDeg[3], const float scale[3])
    {
        if (auto* t = EnsureComponent<Transform>(world, entityId))
        {
            if (FinitePoint(pos))
            {
                t->position = Point(pos);
            }
            if (FinitePoint(rotDeg))
            {
                t->rotation = Point(rotDeg);
            }
            if (FinitePoint(scale))
            {
                t->scale = Point(scale);
            }
            if (auto* mesh = world.GetComponent<MeshRenderer>(static_cast<EntityID>(entityId)))
            {
                mesh->worldMatrixDirty = true;
            }
        }
    }

    bool NativeDiagnostics::WorldGetTransform(const ::World& world, uint32_t entityId, float outPos[3],
                                              float outRotDeg[3], float outScale[3])
    {
        const auto* t = ReadComponent<Transform>(world, entityId);
        if (!t)
        {
            return false;
        }
        CopyPoint(t->position, outPos);
        CopyPoint(t->rotation, outRotDeg);
        CopyPoint(t->scale, outScale);
        return true;
    }

    void NativeDiagnostics::WorldSetMesh(::World& world, uint32_t entityId, std::string_view meshPath, float emissive,
                                         bool visible)
    {
        if (auto* mesh = EnsureComponent<MeshRenderer>(world, entityId))
        {
            mesh->meshPath = meshPath;
            mesh->worldMatrixDirty = true;
            mesh->emissive = emissive;
            mesh->visible = visible;
        }
    }

    void NativeDiagnostics::WorldSetMeshTint(::World& world, uint32_t entityId, float r, float g, float b, float a)
    {
        if (auto* mesh = EnsureComponent<MeshRenderer>(world, entityId))
        {
            mesh->baseColorTint = {r, g, b, a};
        }
    }

    std::string NativeDiagnostics::WorldGetMeshPath(const ::World& world, uint32_t entityId)
    {
        const auto* mesh = ReadComponent<MeshRenderer>(world, entityId);
        return mesh ? mesh->meshPath : std::string{};
    }

    bool NativeDiagnostics::WorldIsMeshVisible(const ::World& world, uint32_t entityId)
    {
        const auto* mesh = ReadComponent<MeshRenderer>(world, entityId);
        return mesh && mesh->visible;
    }

    void NativeDiagnostics::WorldSetHealth(::World& world, uint32_t entityId, float health, float maxHealth,
                                           bool markDeathProcessed)
    {
        if (!std::isfinite(health) || !std::isfinite(maxHealth) || maxHealth <= 0.0f)
        {
            return;
        }
        if (auto* c = EnsureComponent<HealthComponent>(world, entityId))
        {
            c->health = health;
            c->maxHealth = maxHealth;
            c->isDead = health <= 0.0f;
            c->deathProcessed = markDeathProcessed && c->isDead;
        }
    }

    bool NativeDiagnostics::WorldGetHealth(const ::World& world, uint32_t entityId, float& outHealth,
                                           float& outMaxHealth, bool& outIsDead)
    {
        const auto* c = ReadComponent<HealthComponent>(world, entityId);
        if (!c)
        {
            return false;
        }
        outHealth = c->health;
        outMaxHealth = c->maxHealth;
        outIsDead = c->isDead;
        return true;
    }

    void NativeDiagnostics::WorldSetAnimationClips(::World& world, uint32_t entityId, const char* const* clipNames,
                                                   std::size_t count)
    {
        if (!clipNames || !count)
        {
            return;
        }
        AnimationController controller;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (!clipNames[i])
            {
                return;
            }
            controller.availableAnimations.emplace_back(clipNames[i]);
        }

        controller.defaultAnimation = controller.currentAnimation = controller.availableAnimations.front();
        if (auto* c = EnsureComponent<AnimationController>(world, entityId))
        {
            *c = std::move(controller);
        }
    }

    bool NativeDiagnostics::WorldGetAnimationState(const ::World& world, uint32_t entityId, std::string& outCurrentAnim,
                                                   bool& outPlaying)
    {
        const auto* controller = ReadComponent<AnimationController>(world, entityId);
        if (!controller)
        {
            return false;
        }
        outCurrentAnim = controller->currentAnimation;
        outPlaying = controller->playing;
        return true;
    }

    void NativeDiagnostics::WorldAddTag(::World& world, uint32_t entityId, std::string_view tag)
    {
        if (auto* c = EnsureComponent<TagComponent>(world, entityId))
        {
            c->tags.emplace(tag);
        }
    }

    bool NativeDiagnostics::WorldHasTag(const ::World& world, uint32_t entityId, std::string_view tag)
    {
        const auto* c = ReadComponent<TagComponent>(world, entityId);
        return c && c->tags.contains(std::string(tag));
    }

    std::vector<uint32_t> NativeDiagnostics::WorldFindEntitiesByTag(const ::World& world, std::string_view tag)
    {
        std::vector<uint32_t> result;
        const std::string key(tag);
        for (auto e : world.GetEntitiesWith<const TagComponent>())
        {
            if (world.GetComponent<TagComponent>(e)->tags.contains(key))
            {
                result.push_back(static_cast<uint32_t>(e));
            }
        }
        return result;
    }

    std::vector<uint32_t> NativeDiagnostics::WorldFindEntitiesByNamePrefix(const ::World& world,
                                                                           std::string_view prefix)
    {
        std::vector<uint32_t> result;
        // A missing NameComponent reads as an empty name. Include these entities
        // for an unfiltered query, including the base module's health invariant.
        if (prefix.empty())
        {
            for (auto [entity] : world.GetRegistry().storage<entt::entity>()->each())
            {
                result.push_back(static_cast<uint32_t>(entity));
            }
            return result;
        }
        for (auto e : world.GetEntitiesWith<const NameComponent>())
        {
            if (world.GetComponent<NameComponent>(e)->name.starts_with(prefix))
            {
                result.push_back(static_cast<uint32_t>(e));
            }
        }
        return result;
    }

    uint32_t NativeDiagnostics::WorldEnsureMainCamera(::World& world, std::string_view name, const float pos[3],
                                                      const float rotDeg[3], float fovDeg, float nearPlane,
                                                      float farPlane)
    {
        for (auto e : world.GetEntitiesWith<Camera>())
        {
            if (world.GetComponent<Camera>(e)->isMainCamera)
            {
                return static_cast<uint32_t>(e);
            }
        }
        if (!pos || !rotDeg)
        {
            return static_cast<uint32_t>(static_cast<EntityID>(entt::null));
        }
        return WorldCreateCameraEntity(world, name, pos, rotDeg, fovDeg, nearPlane, farPlane, true);
    }

    std::vector<uint32_t> NativeDiagnostics::WorldGetCameraEntities(const ::World& world)
    {
        std::vector<uint32_t> result;
        for (auto e : world.GetEntitiesWith<const Camera>())
        {
            result.push_back(static_cast<uint32_t>(e));
        }
        return result;
    }

    bool NativeDiagnostics::ValidateStringTableKeys(std::string_view filePathUtf8, const char* const* requiredKeys,
                                                    std::size_t keyCount, std::string& outMissingKey)
    {
        outMissingKey.clear();
        StringTable table;
        if ((keyCount && !requiredKeys) || !table.LoadFromFile(std::string(filePathUtf8)))
        {
            return false;
        }
        for (std::size_t i = 0; i < keyCount; ++i)
        {
            if (!requiredKeys[i])
            {
                return false;
            }
            if (!table.HasEntry(requiredKeys[i]))
            {
                outMissingKey = requiredKeys[i];
                return false;
            }
        }

        return true;
    }

    bool NativeDiagnostics::LocalizationLoadLanguage(LocalizationSystem& loc, std::string_view langCode,
                                                     std::string_view filePathUtf8)
    {
        return loc.LoadLanguage(std::string(langCode), std::string(filePathUtf8));
    }

    void NativeDiagnostics::LocalizationSetFallbackLanguage(LocalizationSystem& loc, std::string_view langCode)
    {
        loc.SetFallbackLanguage(std::string(langCode));
    }

    bool NativeDiagnostics::LocalizationSetCurrentLanguage(LocalizationSystem& loc, std::string_view langCode)
    {
        return loc.SetCurrentLanguage(std::string(langCode));
    }

    std::string NativeDiagnostics::LocalizationGetCurrentLanguage(const LocalizationSystem& loc)
    {
        return loc.GetCurrentLanguage();
    }

    std::vector<std::string> NativeDiagnostics::LocalizationGetAvailableLanguages(const LocalizationSystem& loc)
    {
        return loc.GetAvailableLanguages();
    }

    std::string NativeDiagnostics::LocalizationGetString(const LocalizationSystem& loc, std::string_view key)
    {
        return loc.GetString(std::string(key));
    }

    bool NativeDiagnostics::RegisterTagComponentSerializer(ComponentSerializerRegistry* registry)
    {
        // An outgoing module's entry can be shadowed during reload. Never replace a host serializer.
        if (!registry ||
            (registry->HasSerializer("TagComponent") && registry->GetSerializerOwner("TagComponent").empty()))
        {
            return false;
        }
        registry->Register(
            "TagComponent",
            [](const void* component)
            {
                SerializedComponent data;
                data.typeName = "TagComponent";
                auto& tags = data.properties["tags"];
                for (const auto& tag : static_cast<const TagComponent*>(component)->tags)
                {
                    if (!tags.empty())
                    {
                        tags += ',';
                    }
                    tags += tag;
                }

                return data;
            },
            [](::World& world, EntityID entity, const SerializedComponent& data)
            {
                const auto it = data.properties.find("tags");
                if (it == data.properties.end())
                {
                    return;
                }
                std::istringstream input(it->second);
                TagComponent tags;
                for (std::string tag; std::getline(input, tag, ',');)
                {
                    if (!tag.empty())
                    {
                        tags.tags.insert(tag);
                    }
                }
                if (auto* target = EnsureComponent<TagComponent>(world, static_cast<uint32_t>(entity)))
                {
                    *target = std::move(tags);
                }
            });
        return true;
    }

    void NativeDiagnostics::UnregisterTagComponentSerializer(ComponentSerializerRegistry* registry)
    {
        if (registry)
        {
            registry->Unregister("TagComponent");
        }
    }

    bool NativeDiagnostics::SaveSystemQuickSave(SaveSystem* saves, ::World& world)
    {
        SaveMetadata meta;
        meta.saveName = "Showcase QuickSave";
        meta.sceneName = "ShowcaseScene";
        return saves && saves->QuickSave(world, meta);
    }

    bool NativeDiagnostics::SaveSystemQuickLoad(SaveSystem* saves, ::World& world)
    {
        return saves && saves->QuickLoad(world);
    }

    bool NativeDiagnostics::IsCoroutineRunning(const CoroutineScheduler* scheduler, std::string_view name)
    {
        return scheduler && scheduler->IsRunning(std::string(name));
    }

    void NativeDiagnostics::StopCoroutine(CoroutineScheduler* scheduler, std::string_view name)
    {
        if (scheduler)
        {
            scheduler->StopCoroutine(std::string(name));
        }
    }

    bool NativeDiagnostics::StartDelayedGenerationCallback(CoroutineScheduler* scheduler, std::string_view name,
                                                           float delaySeconds, uint64_t generation,
                                                           CoroutineGenerationFn step, void* userData)
    {
        if (!scheduler || name.empty() || !step || !std::isfinite(delaySeconds) || delaySeconds < 0)
        {
            return false;
        }
        scheduler->StartCoroutine(std::string(name))
            .WaitForSeconds(delaySeconds)
            .Do([step, generation, userData]() { step(generation, userData); });
        return true;
    }

    bool NativeDiagnostics::StartChainedShowcaseCoroutine(CoroutineScheduler* scheduler, std::string_view name,
                                                          CoroutineStepFn step0, float delay1Seconds,
                                                          CoroutineStepFn step1, float delay2Seconds,
                                                          CoroutineStepFn step2, void* userData)
    {
        if (!scheduler || name.empty() || !step0 || !step1 || !step2 || !std::isfinite(delay1Seconds) ||
            delay1Seconds < 0 || !std::isfinite(delay2Seconds) || delay2Seconds < 0)
        {
            return false;
        }
        scheduler->StartCoroutine(std::string(name))
            .Do([step0, userData]() { step0(userData); })
            .WaitForSeconds(delay1Seconds)
            .Do([step1, userData]() { step1(userData); })
            .WaitForSeconds(delay2Seconds)
            .Do([step2, userData]() { step2(userData); });
        return true;
    }

    namespace
    {
        std::mutex areaMutex;

        Streaming::SeamlessAreaManager& AreaManager(IEngineContext* context)
        {
            auto* manager = context ? context->GetAreaStreaming() : nullptr;
            return manager ? *manager : Streaming::SeamlessAreaManager::GetInstance();
        }

        bool ValidNames(const char* const* names, std::size_t count)
        {
            return !count ||
                   (names && std::all_of(names, names + count, [](const char* name) { return name && *name; }));
        }

    } // namespace

    bool NativeDiagnostics::StreamingRegisterArea(IEngineContext* context, uint32_t areaId, std::string_view areaName,
                                                  const float boundsMin[3], const float boundsMax[3], int priority,
                                                  const char* const* meshPaths, std::size_t meshCount,
                                                  const char* const* texturePaths, std::size_t textureCount,
                                                  const char* const* audioPaths, std::size_t audioCount)
    {
        if (areaName.empty() || !FinitePoint(boundsMin) || !FinitePoint(boundsMax) ||
            !ValidNames(meshPaths, meshCount) || !ValidNames(texturePaths, textureCount) ||
            !ValidNames(audioPaths, audioCount))
        {
            return false;
        }
        for (int i = 0; i < 3; ++i)
        {
            if (boundsMin[i] > boundsMax[i])
            {
                return false;
            }
        }
        Streaming::AreaDefinition def{};
        def.areaId = areaId;
        def.name = areaName;
        def.boundsMin = Point(boundsMin);
        def.boundsMax = Point(boundsMax);
        def.priority = priority;
        Streaming::SceneManifest manifest;
        manifest.name = areaName;
        if (meshCount)
        {
            manifest.meshPaths.assign(meshPaths, meshPaths + meshCount);
        }
        if (textureCount)
        {
            manifest.texturePaths.assign(texturePaths, texturePaths + textureCount);
        }
        if (audioCount)
        {
            manifest.audioPaths.assign(audioPaths, audioPaths + audioCount);
        }
        auto& manager = AreaManager(context);
        std::lock_guard lock(areaMutex);
        return manager.RegisterModuleArea(def, std::move(manifest));
    }

    void NativeDiagnostics::StreamingUnregisterArea(IEngineContext* context, uint32_t areaId)
    {
        auto& manager = AreaManager(context);
        std::lock_guard lock(areaMutex);
        manager.UnregisterModuleArea(areaId);
    }

    void NativeDiagnostics::StreamingTickFallback(IEngineContext* context, float deltaTime)
    {
        if ((!context || !context->GetAreaStreaming()) && std::isfinite(deltaTime) && deltaTime >= 0)
        {
            Streaming::SeamlessAreaManager::GetInstance().Update(deltaTime);
        }
    }

    namespace
    {
        std::mutex behaviorMutex;
        std::unordered_map<AI::AISystem*, std::unordered_map<std::string, std::size_t>> behaviorRegistrations;
    } // namespace

    bool NativeDiagnostics::RegisterCustomBehaviorTree(AI::AISystem* ai, std::string_view name,
                                                       std::unique_ptr<AI::BehaviorTree> tree)
    {
        if (!ai || name.empty() || !tree)
        {
            return false;
        }
        // All four built-in factories delegate here. Count each successful registration once.
        const std::string key(name);
        std::lock_guard lock(behaviorMutex);
        const AI::BehaviorTree* rawTree = tree.get();
        ai->RegisterBehavior(key, std::move(tree));
        if (ai->GetBehaviorTemplate(key) != rawTree)
        {
            return false;
        }
        ++behaviorRegistrations[ai][key];
        return true;
    }

    bool NativeDiagnostics::RegisterCombatBehaviorTree(AI::AISystem* ai, std::string_view name,
                                                       const AI::AIAgentConfig& config)
    {
        return ai && RegisterCustomBehaviorTree(ai, name, AI::FPSBehaviors::CreateCombatBehavior(config));
    }

    bool NativeDiagnostics::RegisterPatrolBehaviorTree(AI::AISystem* ai, std::string_view name,
                                                       const float (*waypoints)[3], std::size_t count)
    {
        if (!ai || !waypoints || !count)
        {
            return false;
        }
        std::vector<DirectX::XMFLOAT3> points;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (!FinitePoint(waypoints[i]))
            {
                return false;
            }
            points.push_back(Point(waypoints[i]));
        }

        return RegisterCustomBehaviorTree(ai, name, AI::FPSBehaviors::CreatePatrolBehavior(points));
    }

    bool NativeDiagnostics::RegisterGuardBehaviorTree(AI::AISystem* ai, std::string_view name, const float guardPos[3],
                                                      float guardRadius)
    {
        return ai && FinitePoint(guardPos) && std::isfinite(guardRadius) && guardRadius > 0.0f &&
               RegisterCustomBehaviorTree(ai, name,
                                          AI::FPSBehaviors::CreateGuardBehavior(Point(guardPos), guardRadius));
    }

    bool NativeDiagnostics::RegisterFleeBehaviorTree(AI::AISystem* ai, std::string_view name, float fleeDistance)
    {
        return ai && std::isfinite(fleeDistance) && fleeDistance > 0.0f &&
               RegisterCustomBehaviorTree(ai, name, AI::FPSBehaviors::CreateFleeBehavior(fleeDistance));
    }

    void NativeDiagnostics::UnregisterBehaviorTree(AI::AISystem* ai, std::string_view name)
    {
        if (!ai || name.empty())
        {
            return;
        }
        const std::string key(name);
        std::lock_guard lock(behaviorMutex);
        const auto system = behaviorRegistrations.find(ai);
        if (system != behaviorRegistrations.end())
        {
            const auto entry = system->second.find(key);
            if (entry != system->second.end())
            {
                if (--entry->second != 0)
                {
                    return;
                }
                system->second.erase(entry);
                if (system->second.empty())
                {
                    behaviorRegistrations.erase(system);
                }
            }
        }
        ai->UnregisterBehavior(key);
    }

    void NativeDiagnostics::DestructionSetCallback(IDestructionService* service, const void* owner,
                                                   DestructionCallbackFn callback, void* userData)
    {
        auto* system = dynamic_cast<DestructionSystem*>(service);
        if (!system)
        {
            return;
        }

        struct Binding
        {
            const void* owner;
            DestructionCallbackFn callback;
            void* userData;
        };
        struct Subscription
        {
            Delegate<const DestructionEvent&>::HandlerID handler{};
            std::vector<Binding> stack;
        };
        static std::mutex mutex;
        static std::unordered_map<DestructionSystem*, Subscription> subscriptions;

        std::lock_guard lock(mutex);
        if (!callback && !subscriptions.contains(system))
        {
            return;
        }
        auto& subscription = subscriptions[system];
        auto& stack = subscription.stack;
        const bool first = stack.empty();
        std::erase_if(stack, [owner](const Binding& entry) { return entry.owner == owner; });
        if (!callback)
        {
            if (stack.empty())
            {
                system->RemoveDestructionCallback(subscription.handler);
                subscriptions.erase(system);
            }
            return;
        }

        stack.push_back({owner, callback, userData});
        if (first)
        {
            subscription.handler = system->OnDestruction(
                [system](const DestructionEvent& event)
                {
                    Binding current;
                    {
                        std::lock_guard snapshotLock(mutex);
                        const auto it = subscriptions.find(system);
                        if (it == subscriptions.end() || it->second.stack.empty())
                        {
                            return;
                        }
                        current = it->second.stack.back();
                    }
                    const float position[] = {event.position.x, event.position.y, event.position.z};
                    current.callback(event.entityId, event.patternName, position, current.userData);
                });
        }
    }

    struct NativeNavMesh
    {
        std::unique_ptr<AI::NavMeshData> mesh;
        std::unique_ptr<AI::NavMeshQuery> query;
    };
    NativeNavMesh* NativeDiagnostics::BuildNavMesh(const float (*vertices)[3], std::size_t vertexCount,
                                                   const uint32_t* indices, std::size_t indexCount, float cellSize,
                                                   float cellHeight, float edgeMaxLen, float detailSampleDist,
                                                   std::size_t& outTriangleCount)
    {
        outTriangleCount = 0;
        if (!vertices || vertexCount < 3 || !indices || indexCount < 3 || indexCount % 3 || !std::isfinite(cellSize) ||
            cellSize <= 0 || !std::isfinite(cellHeight) || cellHeight <= 0 || !std::isfinite(edgeMaxLen) ||
            edgeMaxLen < 0 || !std::isfinite(detailSampleDist) || detailSampleDist < 0)
        {
            return nullptr;
        }
        std::vector<DirectX::XMFLOAT3> points;
        points.reserve(vertexCount);
        for (std::size_t i = 0; i < vertexCount; ++i)
        {
            if (!FinitePoint(vertices[i]))
            {
                return nullptr;
            }
            points.push_back(Point(vertices[i]));
        }

        if (std::any_of(indices, indices + indexCount, [vertexCount](uint32_t index) { return index >= vertexCount; }))
        {
            return nullptr;
        }
        AI::NavMeshBuildSettings settings;
        settings.cellSize = cellSize;
        settings.cellHeight = cellHeight;
        settings.edgeMaxLen = edgeMaxLen;
        settings.detailSampleDist = detailSampleDist;
        auto handle = std::make_unique<NativeNavMesh>();
        handle->mesh = AI::NavMeshBuilder::Build(points, {indices, indices + indexCount}, settings);
        if (!handle->mesh || handle->mesh->triangles.empty())
        {
            return nullptr;
        }
        handle->query = std::make_unique<AI::NavMeshQuery>(handle->mesh.get());
        outTriangleCount = handle->mesh->triangles.size();
        return handle.release();
    }

    void NativeDiagnostics::DestroyNavMesh(NativeNavMesh* handle)
    {
        delete handle;
    }

    bool NativeDiagnostics::NavMeshFindNearestPoint(const NativeNavMesh* handle, const float point[3],
                                                    float searchRadius, float outPoint[3])
    {
        if (!handle || !FinitePoint(point) || !outPoint || !std::isfinite(searchRadius) || searchRadius < 0)
        {
            return false;
        }
        auto hit = handle->query->FindNearestPoint(Point(point), searchRadius);
        if (!hit.hit)
        {
            return false;
        }
        CopyPoint(hit.position, outPoint);
        return true;
    }

    bool NativeDiagnostics::NavMeshFindPath(const NativeNavMesh* handle, const float start[3], const float end[3],
                                            std::vector<float>& outWaypointXYZ)
    {
        outWaypointXYZ.clear();
        if (!handle || !FinitePoint(start) || !FinitePoint(end))
        {
            return false;
        }
        AI::PathRequest request;
        request.start = Point(start);
        request.end = Point(end);
        const auto path = handle->query->FindPath(request);
        if (!path.found || path.path.empty())
        {
            return false;
        }
        outWaypointXYZ.reserve(path.path.size() * 3);
        for (const auto& p : path.path)
        {
            outWaypointXYZ.insert(outWaypointXYZ.end(), {p.position.x, p.position.y, p.position.z});
        }
        return true;
    }

    namespace
    {
        using Gameplay::QuestSystem;

        NativeQuestObjective ToNative(const Gameplay::QuestObjective& obj)
        {
            return {obj.description, static_cast<uint8_t>(obj.type), obj.targetId, obj.requiredCount, obj.currentCount};
        }

        NativeQuestDefinition ToNative(const Gameplay::QuestDefinition& def)
        {
            NativeQuestDefinition result{def.questId,       def.name,     def.description, {},
                                         def.requiredLevel, def.xpReward, def.itemRewards, def.prerequisiteQuestId};
            for (const auto& obj : def.objectives)
            {
                result.objectives.push_back(ToNative(obj));
            }
            return result;
        }

        std::vector<Gameplay::QuestProgressSnapshot> ToEngine(const std::vector<NativeQuestProgress>& snapshot)
        {
            std::vector<Gameplay::QuestProgressSnapshot> result;
            result.reserve(snapshot.size());
            for (const auto& p : snapshot)
            {
                result.push_back({p.questId, static_cast<Gameplay::QuestState>(p.state), p.objectiveCounts});
            }
            return result;
        }

        struct QuestPolicy final : QuestSystem::IQuestPolicy
        {
            NativeDiagnostics::QuestCanStartFn canStart{};
            NativeDiagnostics::QuestLifecycleFn started{};
            NativeDiagnostics::QuestObjectiveFn progress{};
            NativeDiagnostics::QuestLifecycleFn completed{};
            void* data{};

            bool CanStartQuest(uint32_t id, const Gameplay::QuestDefinition& def) const override
            {
                return !canStart || canStart(id, ToNative(def), data);
            }

            void OnQuestStarted(uint32_t id, const Gameplay::QuestDefinition& def) override
            {
                if (started)
                {
                    started(id, ToNative(def), data);
                }
            }

            void OnObjectiveProgress(uint32_t id, uint32_t questId, const Gameplay::QuestObjective& obj) override
            {
                if (progress)
                {
                    progress(id, questId, ToNative(obj), data);
                }
            }

            void OnQuestCompleted(uint32_t id, const Gameplay::QuestDefinition& def) override
            {
                if (completed)
                {
                    completed(id, ToNative(def), data);
                }
            }
        };

        // QuestSystem borrows a stable pointer for each overlapping module generation.
        // Removing a failed replacement must restore the previous owner's callbacks.
        auto& QuestPolicies()
        {
            static std::unordered_map<const void*, QuestPolicy> policies;
            return policies;
        }

    } // namespace

    void NativeDiagnostics::QuestSetPolicy(const void* owner, QuestCanStartFn canStart, QuestLifecycleFn onStarted,
                                           QuestObjectiveFn onProgress, QuestLifecycleFn onCompleted, void* userData)
    {
        auto& quests = QuestSystem::GetInstance();
        auto& policies = QuestPolicies();
        if (!canStart && !onStarted && !onProgress && !onCompleted)
        {
            quests.SetPolicy(nullptr, owner);
            policies.erase(owner);
            return;
        }

        auto& adapter = policies[owner];
        adapter.canStart = canStart;
        adapter.started = onStarted;
        adapter.progress = onProgress;
        adapter.completed = onCompleted;
        adapter.data = userData;
        quests.SetPolicy(&adapter, owner);
    }

    bool NativeDiagnostics::QuestIsPolicyOwnedBy(const void* owner)
    {
        const auto& policies = QuestPolicies();
        const auto it = policies.find(owner);
        return it != policies.end() && QuestSystem::GetInstance().GetPolicy() == &it->second;
    }

    void NativeDiagnostics::QuestRegister(const NativeQuestDefinition& def)
    {
        Gameplay::QuestDefinition quest{def.questId,       def.name,     def.description, {},
                                        def.requiredLevel, def.xpReward, def.itemRewards, def.prerequisiteQuestId};
        for (const auto& obj : def.objectives)
        {
            if (obj.type > static_cast<uint8_t>(Gameplay::QuestObjective::Type::Custom))
            {
                return;
            }
            quest.objectives.push_back({obj.description, static_cast<Gameplay::QuestObjective::Type>(obj.type),
                                        obj.targetId, obj.requiredCount, obj.currentCount});
        }

        QuestSystem::GetInstance().RegisterQuest(quest);
    }

    bool NativeDiagnostics::QuestGetDefinition(uint32_t questId, NativeQuestDefinition& outDef)
    {
        const auto* def = QuestSystem::GetInstance().GetQuestDef(questId);
        if (!def)
        {
            return false;
        }
        outDef = ToNative(*def);
        return true;
    }

    bool NativeDiagnostics::QuestStart(uint32_t entityId, uint32_t questId)
    {
        return QuestSystem::GetInstance().StartQuest(entityId, questId);
    }

    bool NativeDiagnostics::QuestAbandon(uint32_t entityId, uint32_t questId)
    {
        return QuestSystem::GetInstance().AbandonQuest(entityId, questId);
    }

    uint8_t NativeDiagnostics::QuestGetState(uint32_t entityId, uint32_t questId)
    {
        return static_cast<uint8_t>(QuestSystem::GetInstance().GetQuestState(entityId, questId));
    }

    void NativeDiagnostics::QuestReportProgress(uint32_t entityId, uint8_t objectiveType, uint32_t targetId,
                                                uint32_t count)
    {
        if (objectiveType <= static_cast<uint8_t>(Gameplay::QuestObjective::Type::Custom))
        {
            QuestSystem::GetInstance().ReportProgress(
                entityId, static_cast<Gameplay::QuestObjective::Type>(objectiveType), targetId, count);
        }
    }

    bool NativeDiagnostics::QuestIsComplete(uint32_t entityId, uint32_t questId)
    {
        return QuestSystem::GetInstance().IsQuestComplete(entityId, questId);
    }

    bool NativeDiagnostics::QuestComplete(uint32_t entityId, uint32_t questId)
    {
        return QuestSystem::GetInstance().CompleteQuest(entityId, questId);
    }

    std::vector<uint32_t> NativeDiagnostics::QuestGetActive(uint32_t entityId)
    {
        return QuestSystem::GetInstance().GetActiveQuests(entityId);
    }

    std::vector<uint32_t> NativeDiagnostics::QuestGetCompleted(uint32_t entityId)
    {
        return QuestSystem::GetInstance().GetCompletedQuests(entityId);
    }

    std::vector<NativeQuestProgress> NativeDiagnostics::QuestCaptureEntityState(uint32_t entityId)
    {
        std::vector<NativeQuestProgress> result;
        for (auto& p : QuestSystem::GetInstance().CaptureEntityState(entityId))
        {
            result.push_back({p.questId, static_cast<uint8_t>(p.state), std::move(p.objectiveCounts)});
        }
        return result;
    }

    bool NativeDiagnostics::QuestValidateEntityState(const std::vector<NativeQuestProgress>& snapshot)
    {
        return QuestSystem::GetInstance().ValidateEntityState(ToEngine(snapshot));
    }

    bool NativeDiagnostics::QuestRestoreEntityState(uint32_t entityId, const std::vector<NativeQuestProgress>& snapshot)
    {
        return QuestSystem::GetInstance().RestoreEntityState(entityId, ToEngine(snapshot));
    }

    void NativeDiagnostics::QuestClearEntityState(uint32_t entityId)
    {
        QuestSystem::GetInstance().ClearEntityState(entityId);
    }

    std::string NativeDiagnostics::QuestGetConsoleStatus()
    {
        return QuestSystem::GetInstance().Console_GetStatus();
    }

    // The public SDK only forward-declares DialogueSystem. Keep the checked downcast in the host.
    DialogueSystem* NativeDiagnostics::ResolveNativeDialogue(IEngineContext* context)
    {
        if (!context)
        {
            return nullptr;
        }
        if (auto* dialogue = context->GetDialogue())
        {
            return dialogue;
        }
        return dynamic_cast<DialogueSystem*>(ResolveDialogueService(context));
    }

    namespace
    {
        std::mutex dialogueMutex;
        std::unordered_map<DialogueSystem*, std::unordered_set<const void*>> dialogueOwners;
    } // namespace

    void NativeDiagnostics::DialogueRegisterCondition(DialogueSystem* dlg, std::string_view name,
                                                      DialogueConditionFn fn, void* userData, const void* owner)
    {
        if (!dlg || !fn || name.empty())
        {
            return;
        }
        std::lock_guard lock(dialogueMutex);
        if (owner)
        {
            dialogueOwners[dlg].insert(owner);
        }
        dlg->RegisterCondition(
            std::string(name), [fn, userData](const std::string& param) { return fn(param, userData); }, owner);
    }

    void NativeDiagnostics::DialogueRegisterEventAction(DialogueSystem* dlg, std::string_view name, DialogueActionFn fn,
                                                        void* userData, const void* owner)
    {
        if (!dlg || !fn || name.empty())
        {
            return;
        }
        std::lock_guard lock(dialogueMutex);
        if (owner)
        {
            dialogueOwners[dlg].insert(owner);
        }
        dlg->RegisterEventAction(
            std::string(name), [fn, userData](const std::string& payload) { fn(payload, userData); }, owner);
    }

    std::string NativeDiagnostics::DialogueGetVariable(const DialogueSystem* dlg, std::string_view key)
    {
        return dlg ? dlg->GetVariable(std::string(key)) : std::string{};
    }

    void NativeDiagnostics::DialogueCleanupModule(DialogueSystem* dlg, std::string_view treeId, const void* owner)
    {
        if (!dlg)
        {
            return;
        }
        {
            std::lock_guard lock(dialogueMutex);
            dlg->RemoveOwnedActions(owner);
            const auto it = dialogueOwners.find(dlg);
            if (it != dialogueOwners.end())
            {
                it->second.erase(owner);
                if (!it->second.empty())
                {
                    return;
                }
                dialogueOwners.erase(it);
            }
        }
        // UnregisterTree can call conversation-ended handlers. Never hold the registry lock across them.
        if (!treeId.empty())
        {
            dlg->UnregisterTree(std::string(treeId));
        }
    }

    void NativeDiagnostics::RegisterArpgDefaultAbilities(Gameplay::AbilitySystem& abilities)
    {
        // Stable ability and aura IDs overwrite prior definitions. Only the proc list is append-only.
        using Spark::Gameplay::AbilityDefinition;
        using Spark::Gameplay::AbilitySchool;
        using Spark::Gameplay::AbilityTargetType;
        using Spark::Gameplay::AuraDefinition;
        using Spark::Gameplay::AuraStackType;
        using Spark::Gameplay::AuraType;
        using Spark::Gameplay::EffectType;
        using Spark::Gameplay::ProcDefinition;
        using Spark::Gameplay::ProcTrigger;

        const bool definitionsAlreadyRegistered = abilities.GetAuraDef(0xA0020004u) != nullptr;

        AbilityDefinition fireball;
        fireball.id = 0xA0010001u;
        fireball.name = "ARPG Fireball";
        fireball.description = "Launches a fire projectile at a single target.";
        fireball.targetType = AbilityTargetType::Projectile;
        fireball.range = 24.0f;
        fireball.castTime = 0.35f;
        fireball.cooldown = 1.5f;
        fireball.resourceCost = 12.0f;
        fireball.effects.push_back({EffectType::Damage, 45.0f, 1.0f, AbilitySchool::Fire});
        abilities.RegisterAbility(fireball);

        AbilityDefinition whirlwind;
        whirlwind.id = 0xA0010002u;
        whirlwind.name = "ARPG Whirlwind";
        whirlwind.description = "Strikes nearby enemies while the hero spins.";
        whirlwind.targetType = AbilityTargetType::AreaOfEffect;
        whirlwind.radius = 4.0f;
        whirlwind.cooldown = 4.0f;
        whirlwind.resourceCost = 18.0f;
        whirlwind.requiresTarget = false;
        whirlwind.canCastWhileMoving = true;
        whirlwind.effects.push_back({EffectType::Damage, 35.0f, 1.0f, AbilitySchool::Physical});
        abilities.RegisterAbility(whirlwind);

        AbilityDefinition raiseSkeleton;
        raiseSkeleton.id = 0xA0010003u;
        raiseSkeleton.name = "ARPG Raise Skeleton";
        raiseSkeleton.description = "Summons an allied skeleton warrior.";
        raiseSkeleton.targetType = AbilityTargetType::Self;
        raiseSkeleton.cooldown = 5.0f;
        raiseSkeleton.resourceCost = 15.0f;
        raiseSkeleton.requiresTarget = false;
        raiseSkeleton.effects.push_back({EffectType::Summon, 0.0f, 1.0f, AbilitySchool::Shadow, 0, 0xA0030001u});
        abilities.RegisterAbility(raiseSkeleton);

        AbilityDefinition holyLight;
        holyLight.id = 0xA0010004u;
        holyLight.name = "ARPG Holy Light";
        holyLight.description = "Restores health to the selected ally.";
        holyLight.targetType = AbilityTargetType::SingleTarget;
        holyLight.range = 18.0f;
        holyLight.castTime = 0.25f;
        holyLight.cooldown = 2.0f;
        holyLight.resourceCost = 10.0f;
        holyLight.effects.push_back({EffectType::Heal, 40.0f, 1.0f, AbilitySchool::Holy});
        abilities.RegisterAbility(holyLight);

        AuraDefinition holyShield;
        holyShield.id = 0xA0020001u;
        holyShield.name = "ARPG Holy Shield";
        holyShield.type = AuraType::Shield;
        holyShield.school = AbilitySchool::Holy;
        holyShield.duration = 8.0f;
        holyShield.flatModifier = 40.0f;
        abilities.RegisterAura(holyShield);

        AuraDefinition boneArmor;
        boneArmor.id = 0xA0020002u;
        boneArmor.name = "ARPG Bone Armor";
        boneArmor.type = AuraType::Shield;
        boneArmor.school = AbilitySchool::Shadow;
        boneArmor.duration = 10.0f;
        boneArmor.flatModifier = 30.0f;
        abilities.RegisterAura(boneArmor);

        AuraDefinition poison;
        poison.id = 0xA0020003u;
        poison.name = "ARPG Poison";
        poison.type = AuraType::DamageOverTime;
        poison.school = AbilitySchool::Nature;
        poison.duration = 6.0f;
        poison.tickInterval = 1.0f;
        poison.valuePerTick = 7.0f;
        poison.stackType = AuraStackType::Stacking;
        poison.maxStacks = 3;
        abilities.RegisterAura(poison);

        AuraDefinition fireMastery;
        fireMastery.id = 0xA0020004u;
        fireMastery.name = "ARPG Fire Mastery";
        fireMastery.type = AuraType::ModifyDamageDealt;
        fireMastery.school = AbilitySchool::Fire;
        fireMastery.duration = 0.0f;
        fireMastery.percentModifier = 0.15f;
        fireMastery.isPermanent = true;
        abilities.RegisterAura(fireMastery);

        if (!definitionsAlreadyRegistered)
        {
            ProcDefinition fireMasteryProc;
            fireMasteryProc.sourceAuraId = 0xA0020004u;
            fireMasteryProc.triggeredAbilityId = 0xA0010001u;
            fireMasteryProc.triggerMask = static_cast<uint32_t>(ProcTrigger::OnDealDamage);
            fireMasteryProc.chance = 10.0f;
            fireMasteryProc.cooldown = 2.0f;
            fireMasteryProc.schoolMask = 1u << static_cast<uint32_t>(AbilitySchool::Fire);
            abilities.RegisterProc(fireMasteryProc);
        }
    }

    struct NativeAnimStateMachine
    {
        Animation::AnimationStateMachine machine;
    };

    NativeAnimStateMachine* NativeDiagnostics::CreateHeroAnimStateMachine(Animation::AnimationManager* animMgr,
                                                                          float attackDuration, float castDuration)
    {
        auto hero = std::make_unique<NativeAnimStateMachine>();
        auto add = [&](const char* name, const char* clipName, float duration, bool loop)
        {
            Animation::AnimationState state;
            state.name = name;
            state.clipName = clipName;
            state.speed = 1.0f;
            state.loop = loop;
            hero->machine.AddState(state);
            if (animMgr)
            {
                auto clip = std::make_shared<Animation::AnimationClip>();
                clip->name = clipName;
                clip->duration = duration;
                clip->ticksPerSecond = 30.0f;
                clip->loop = loop;
                animMgr->RegisterClip(clipName, clip);
            }
        };
        add("Idle", "arpg_hero_idle", 1.0f, true);
        add("Run", "arpg_hero_run", 0.75f, true);
        add("Attack", "arpg_hero_attack", attackDuration, false);
        add("Cast", "arpg_hero_cast", castDuration, false);
        add("Die", "arpg_hero_death", 1.2f, false);
        hero->machine.SetDefaultState("Idle");
        hero->machine.ForceState("Idle");
        return hero.release();
    }

    void NativeDiagnostics::ForceHeroAnimState(NativeAnimStateMachine* sm, std::string_view stateName)
    {
        if (sm)
        {
            sm->machine.ForceState(std::string(stateName));
        }
    }

    void NativeDiagnostics::UpdateHeroAnimStateMachine(NativeAnimStateMachine* sm, float deltaTime)
    {
        if (sm && std::isfinite(deltaTime) && deltaTime >= 0)
        {
            sm->machine.Update(deltaTime);
        }
    }

    std::string NativeDiagnostics::GetHeroAnimCurrentState(const NativeAnimStateMachine* sm)
    {
        return sm ? sm->machine.GetCurrentStateName() : std::string{};
    }

    void NativeDiagnostics::DestroyHeroAnimStateMachine(NativeAnimStateMachine* sm)
    {
        delete sm;
    }

    struct NativeUiHudPanel
    {
        UI::UIPanel* panel{};
        std::vector<UI::UILabel*> labels;
        std::vector<UI::UIProgressBar*> bars;
    };

    NativeUiHudPanel* NativeDiagnostics::CreateHudPanel(UI::UISystem* ui, std::string_view panelName, float x, float y,
                                                        float w, float h, const char* const* labelNames,
                                                        std::size_t labelCount, const char* const* barNames,
                                                        std::size_t barCount)
    {
        if (!ui || panelName.empty() || !ValidNames(labelNames, labelCount) || !ValidNames(barNames, barCount))
        {
            return nullptr;
        }
        auto hud = std::make_unique<NativeUiHudPanel>();
        hud->panel = ui->GetCanvas().CreatePanel(std::string(panelName));
        auto* panel = hud->panel;
        if (!panel)
        {
            return nullptr;
        }
        panel->SetAnchor(UI::Anchor::TopLeft);
        panel->SetLayout(UI::LayoutDirection::Vertical);
        panel->SetPosition(x, y);
        panel->SetSize(w, h);
        for (std::size_t i = 0; i < labelCount; ++i)
        {
            hud->labels.push_back(panel->CreateLabel(labelNames[i], ""));
        }
        for (std::size_t i = 0; i < barCount; ++i)
        {
            auto* bar = panel->CreateProgressBar(barNames[i]);
            bar->SetSize((std::max)(0.0f, w - 40.0f), 16.0f);
            hud->bars.push_back(bar);
        }

        return hud.release();
    }

    void NativeDiagnostics::UpdateHudPanel(NativeUiHudPanel* hud, const std::string* labelTexts, std::size_t labelCount,
                                           const float* barFractions, std::size_t barCount)
    {
        if (!hud)
        {
            return;
        }
        for (std::size_t i = 0; labelTexts && i < (std::min)(labelCount, hud->labels.size()); ++i)
        {
            hud->labels[i]->SetText(labelTexts[i]);
        }
        for (std::size_t i = 0; barFractions && i < (std::min)(barCount, hud->bars.size()); ++i)
        {
            hud->bars[i]->SetValue(std::isfinite(barFractions[i]) ? std::clamp(barFractions[i], 0.0f, 1.0f) : 0.0f);
        }
    }

    void NativeDiagnostics::DestroyHudPanel(UI::UISystem* ui, NativeUiHudPanel* hud)
    {
        if (ui && hud)
        {
            ui->GetCanvas().RemovePanel(hud->panel);
        }
        delete hud;
    }


    bool NativeDiagnostics::CryptoSha256(const uint8_t* data, std::size_t len, uint8_t outDigest[32])
    {
        if (!outDigest || (len && !data) || sodium_init() < 0)
        {
            return false;
        }
        crypto_hash_sha256_state state{};
        const auto wipe = MakeScopeExit([&] { SecureErase(&state, sizeof(state)); });
        return crypto_hash_sha256_init(&state) == 0 && (!len || crypto_hash_sha256_update(&state, data, len) == 0) &&
               crypto_hash_sha256_final(&state, outDigest) == 0;
    }

    namespace
    {
        using HmacState = crypto_auth_hmacsha256_state;

        bool FinishHmac(const HmacState& prepared, const uint8_t* data, std::size_t len, uint8_t* digest)
        {
            auto state = prepared;
            const auto wipe = MakeScopeExit([&] { SecureErase(&state, sizeof(state)); });
            return (!len || crypto_auth_hmacsha256_update(&state, data, len) == 0) &&
                   crypto_auth_hmacsha256_final(&state, digest) == 0;
        }

        bool PrepareHmac(HmacState& state, const uint8_t* key, std::size_t len)
        {
            constexpr uint8_t empty = 0;
            return (key || !len) && sodium_init() >= 0 &&
                   crypto_auth_hmacsha256_init(&state, len ? key : &empty, len) == 0;
        }
    } // namespace

    bool NativeDiagnostics::CryptoHmacSha256(const uint8_t* key, std::size_t keyLen, const uint8_t* data,
                                             std::size_t dataLen, uint8_t outDigest[32])
    {
        HmacState prepared{};
        const auto wipe = MakeScopeExit([&] { SecureErase(&prepared, sizeof(prepared)); });
        return outDigest && (data || !dataLen) && PrepareHmac(prepared, key, keyLen) &&
               FinishHmac(prepared, data, dataLen, outDigest);
    }

    bool NativeDiagnostics::CryptoPbkdf2HmacSha256(const uint8_t* password, std::size_t passwordLen,
                                                   const uint8_t* salt, std::size_t saltLen, uint32_t iterations,
                                                   uint8_t* outDerivedKey, std::size_t dkLen)
    {
        constexpr std::size_t width = crypto_auth_hmacsha256_BYTES;
        if (!outDerivedKey || !iterations || !dkLen || (dkLen - 1) / width >= UINT32_MAX || (!salt && saltLen))
        {
            return false;
        }

        HmacState keyed{}, salted{};
        uint8_t u[width]{}, block[width]{};
        const auto wipe = MakeScopeExit(
            [&]
            {
                SecureErase(&keyed, sizeof(keyed));
                SecureErase(&salted, sizeof(salted));
                SecureErase(u, sizeof(u));
                SecureErase(block, sizeof(block));
            });
        if (!PrepareHmac(keyed, password, passwordLen))
        {
            return false;
        }
        salted = keyed;
        if (saltLen && crypto_auth_hmacsha256_update(&salted, salt, saltLen) != 0)
        {
            return false;
        }

        // RFC 8018 section 5.2: U1 uses salt || INT_32_BE(i), subsequent rounds use Uj-1.
        for (uint32_t i = 1; dkLen; ++i)
        {
            const uint8_t counter[] = {static_cast<uint8_t>(i >> 24), static_cast<uint8_t>(i >> 16),
                                       static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i)};
            if (!FinishHmac(salted, counter, sizeof(counter), u))
            {
                return false;
            }
            std::memcpy(block, u, width);
            for (uint32_t round = 1; round < iterations; ++round)
            {
                if (!FinishHmac(keyed, u, width, u))
                {
                    return false;
                }
                for (std::size_t k = 0; k < width; ++k)
                {
                    block[k] ^= u[k];
                }
            }
            const auto bytes = (std::min)(dkLen, width);
            std::memcpy(outDerivedKey, block, bytes);
            outDerivedKey += bytes;
            dkLen -= bytes;
        }
        return true;
    }

    void NativeDiagnostics::SecureRandomFill(void* buffer, std::size_t size)
    {
        if (size && buffer && !SecureRandom::Fill(buffer, size))
        {
            throw std::runtime_error("Secure random generation failed");
        }
    }

    std::string NativeDiagnostics::SecureRandomHexToken(std::size_t byteCount)
    {
        return SecureRandom::HexToken(byteCount);
    }

    std::string NativeDiagnostics::PasswordHashCreate(std::string_view password)
    {
        return PasswordHash::Create(password);
    }

    bool NativeDiagnostics::PasswordHashVerify(std::string_view password, std::string_view encodedHash)
    {
        return PasswordHash::Verify(password, encodedHash);
    }

    namespace
    {
        // EngineSdkConsole and the null-context fallback share the same registry.
        // Injected consoles are independent, even when the command names coincide.
        IConsole* InjectedConsole(IEngineContext* context)
        {
            auto* console = context ? context->GetConsole() : nullptr;
            return dynamic_cast<::EngineSdkConsole*>(console) ? nullptr : console;
        }

        struct CommandBinding
        {
            NativeConsoleCommandFn fn;
            void* userData;
        };

        struct CommandOwner
        {
            const void* owner;
            std::weak_ptr<CommandBinding> binding;
        };

        struct CommandOwners
        {
            std::mutex mutex;
            using History = std::vector<CommandOwner>;
            std::unordered_map<IConsole*, std::unordered_map<std::string, History>> byConsole;

            // SimpleConsole retains shadowed handlers until commit, or restores
            // them on rollback. Follow actual handler lifetimes even when the
            // module manager sweeps a failed replacement without calling us.
            static void Prune(History& entries)
            {
                std::erase_if(entries, [](const auto& entry) { return entry.binding.expired(); });
            }
        };

        CommandOwners& ConsoleOwners()
        {
            static CommandOwners owners;
            return owners;
        }

        void PrintConsole(IEngineContext* context, std::string_view message, const char* severity)
        {
            if (auto* console = context ? context->GetConsole() : nullptr)
            {
                console->Print(message, severity);
            }
            else
            {
                SimpleConsole::GetInstance().Log(std::string(message), severity);
            }
        }
    } // namespace

    void NativeDiagnostics::ConsoleRegisterCommand(IEngineContext* context, std::string_view name,
                                                   NativeConsoleCommandFn fn, void* userData,
                                                   std::string_view description, std::string_view category,
                                                   std::string_view usage, bool sensitive, const void* owner)
    {
        if (!fn || name.empty())
        {
            return;
        }
        auto* console = InjectedConsole(context);
        const std::string command(name);
        const auto binding = std::make_shared<CommandBinding>(fn, userData);
        auto handler = [binding](const std::vector<std::string>& args) { return binding->fn(args, binding->userData); };
        // Registration and removal are game-thread operations. Never take the
        // host lifecycle lock or call an injected console under the index mutex.
        bool registered;
        if (console)
        {
            registered = console->RegisterCommand(name, handler, description, category, usage);
        }
        else if (sensitive)
        {
            registered = SimpleConsole::GetInstance().RegisterSensitiveCommand(
                command, handler, std::string(description), std::string(category), std::string(usage));
        }
        else
        {
            registered = SimpleConsole::GetInstance().RegisterCommand(command, handler, std::string(description),
                                                                      std::string(category), std::string(usage));
        }
        if (!registered)
        {
            return;
        }
        auto& owners = ConsoleOwners();
        std::lock_guard guard(owners.mutex);
        auto& entries = owners.byConsole[console][command];
        if (console)
        {
            entries.clear();
        }
        else
        {
            CommandOwners::Prune(entries);
        }
        entries.push_back({owner, binding});
    }

    void NativeDiagnostics::ConsoleUnregisterCommand(IEngineContext* context, std::string_view name, const void* owner)
    {
        auto* console = InjectedConsole(context);
        const std::string command(name);
        {
            auto& owners = ConsoleOwners();
            std::lock_guard guard(owners.mutex);
            auto registry = owners.byConsole.find(console);
            if (registry == owners.byConsole.end())
            {
                return;
            }
            auto entry = registry->second.find(command);
            if (entry == registry->second.end())
            {
                return;
            }
            auto& entries = entry->second;
            if (!console)
            {
                CommandOwners::Prune(entries);
            }
            // Replacement OnLoad can precede outgoing OnUnload.
            if (entries.empty() || entries.back().owner != owner)
            {
                return;
            }
            entries.pop_back();
            if (entries.empty())
            {
                registry->second.erase(entry);
            }
            if (registry->second.empty())
            {
                owners.byConsole.erase(registry);
            }
        }
        if (console)
        {
            console->UnregisterCommand(name);
        }
        else
        {
            SimpleConsole::GetInstance().UnregisterCommand(command);
        }
    }

    bool NativeDiagnostics::ConsoleHasCommand(IEngineContext* context, std::string_view name)
    {
        auto* console = InjectedConsole(context);
        if (!console)
        {
            return SimpleConsole::GetInstance().HasCommand(std::string(name));
        }
        auto& owners = ConsoleOwners();
        std::lock_guard guard(owners.mutex);
        auto registry = owners.byConsole.find(console);
        return registry != owners.byConsole.end() && registry->second.contains(std::string(name));
    }

    void NativeDiagnostics::ConsoleLogInfo(IEngineContext* context, std::string_view message)
    {
        PrintConsole(context, message, "INFO");
    }

    void NativeDiagnostics::ConsoleLogWarning(IEngineContext* context, std::string_view message)
    {
        PrintConsole(context, message, "WARNING");
    }

    void NativeDiagnostics::ConsoleLogError(IEngineContext* context, std::string_view message)
    {
        PrintConsole(context, message, "ERROR");
    }

    namespace
    {
        struct WorldLifetime
        {
            std::shared_ptr<bool> aliveFlag;
            ~WorldLifetime()
            {
                if (aliveFlag)
                {
                    *aliveFlag = false;
                }
            }
        };

        struct OwnerProbe
        {
            uint64_t nonce = 0;
            NativeWorldLifetimeToken token;
        };

        struct CustomPods
        {
            std::unordered_map<std::string, std::pair<std::size_t, std::shared_ptr<void>>> slots;
        };

        template <typename... Components> std::vector<uint32_t> CollectEntities(const ::World& world)
        {
            std::vector<uint32_t> ids;
            for (auto entity : world.GetEntitiesWith<const Components...>())
            {
                ids.push_back(static_cast<uint32_t>(entity));
            }
            return ids;
        }
    } // namespace

    NativeWorldLifetimeToken NativeDiagnostics::WorldCreateLifetimeToken(const std::shared_ptr<bool>& aliveFlag)
    {
        auto lifetime = std::make_shared<WorldLifetime>();
        lifetime->aliveFlag = aliveFlag;
        return lifetime;
    }

    void NativeDiagnostics::WorldAttachOwnerProbe(::World& world, uint32_t entityId, uint64_t ownerNonce,
                                                  const NativeWorldLifetimeToken& token)
    {
        if (auto* probe = EnsureComponent<OwnerProbe>(world, entityId))
        {
            *probe = {ownerNonce, token};
        }
    }

    bool NativeDiagnostics::WorldIsOwnedByNonce(const ::World& world, uint32_t entityId, uint64_t ownerNonce)
    {
        const auto* probe = ReadComponent<OwnerProbe>(world, entityId);
        return probe && probe->nonce == ownerNonce;
    }

    bool NativeDiagnostics::WorldDestroyOwnedByNonce(::World& world, uint32_t entityId, uint64_t ownerNonce)
    {
        if (!WorldIsOwnedByNonce(world, entityId, ownerNonce))
        {
            return false;
        }
        WorldDestroyEntity(world, entityId);
        return true;
    }

    bool NativeDiagnostics::WorldHasForeignMainCamera(const ::World& world, uint64_t ignoreOwnerNonce)
    {
        for (auto entity : world.GetEntitiesWith<const Camera>())
        {
            if (world.GetComponent<Camera>(entity)->isMainCamera &&
                !WorldIsOwnedByNonce(world, static_cast<uint32_t>(entity), ignoreOwnerNonce))
            {
                return true;
            }
        }
        return false;
    }

    uint32_t NativeDiagnostics::WorldCreateCameraEntity(::World& world, std::string_view name, const float pos[3],
                                                        const float rotDeg[3], float fovDeg, float nearPlane,
                                                        float farPlane, bool isMainCamera)
    {
        if ((pos && !FinitePoint(pos)) || (rotDeg && !FinitePoint(rotDeg)) ||
            !(fovDeg > 0 && fovDeg < 180 && nearPlane > 0 && farPlane > nearPlane && std::isfinite(farPlane)))
        {
            return static_cast<uint32_t>(static_cast<EntityID>(entt::null));
        }
        const auto id = WorldCreateEntity(world, name);
        WorldSetTransform(world, id, pos, rotDeg, nullptr);
        world.AddComponent<Camera>(static_cast<EntityID>(id), Camera{fovDeg, nearPlane, farPlane, isMainCamera});
        return id;
    }

    bool NativeDiagnostics::WorldHasCamera(const ::World& world, uint32_t entityId)
    {
        return ReadComponent<Camera>(world, entityId) != nullptr;
    }

    bool NativeDiagnostics::WorldHasTransform(const ::World& world, uint32_t entityId)
    {
        return ReadComponent<Transform>(world, entityId) != nullptr;
    }

    bool NativeDiagnostics::WorldHasMesh(const ::World& world, uint32_t entityId)
    {
        return ReadComponent<MeshRenderer>(world, entityId) != nullptr;
    }

    void NativeDiagnostics::WorldSetMeshProperties(::World& world, uint32_t entityId, std::string_view meshPath,
                                                   std::string_view materialPath, const float baseColorTint[4],
                                                   float emissive, bool visible, bool castShadows)
    {
        if (auto* mesh = EnsureComponent<MeshRenderer>(world, entityId))
        {
            mesh->meshPath = meshPath;
            mesh->materialPath = materialPath;
            if (baseColorTint)
            {
                mesh->baseColorTint = {baseColorTint[0], baseColorTint[1], baseColorTint[2], baseColorTint[3]};
            }
            mesh->emissive = emissive;
            mesh->visible = visible;
            mesh->castShadows = castShadows;
            mesh->worldMatrixDirty = true;
        }
    }

    bool NativeDiagnostics::WorldGetMeshProperties(const ::World& world, uint32_t entityId, std::string& outMeshPath,
                                                   std::string& outMaterialPath, float outBaseColorTint[4],
                                                   float& outEmissive, bool& outVisible, bool& outCastShadows)
    {
        const auto* mesh = ReadComponent<MeshRenderer>(world, entityId);
        if (!mesh)
        {
            return false;
        }
        outMeshPath = mesh->meshPath;
        outMaterialPath = mesh->materialPath;
        if (outBaseColorTint)
        {
            outBaseColorTint[0] = mesh->baseColorTint.x;
            outBaseColorTint[1] = mesh->baseColorTint.y;
            outBaseColorTint[2] = mesh->baseColorTint.z;
            outBaseColorTint[3] = mesh->baseColorTint.w;
        }
        outEmissive = mesh->emissive;
        outVisible = mesh->visible;
        outCastShadows = mesh->castShadows;
        return true;
    }

    void NativeDiagnostics::WorldSetMeshVisible(::World& world, uint32_t entityId, bool visible)
    {
        if (WorldHasMesh(world, entityId))
        {
            world.GetComponent<MeshRenderer>(static_cast<EntityID>(entityId))->visible = visible;
        }
    }

    void NativeDiagnostics::WorldSetMeshEmissive(::World& world, uint32_t entityId, float emissive)
    {
        if (WorldHasMesh(world, entityId))
        {
            world.GetComponent<MeshRenderer>(static_cast<EntityID>(entityId))->emissive = emissive;
        }
    }

    void NativeDiagnostics::WorldRemoveMesh(::World& world, uint32_t entityId)
    {
        if (WorldHasMesh(world, entityId))
        {
            world.RemoveComponent<MeshRenderer>(static_cast<EntityID>(entityId));
        }
    }

    std::vector<uint32_t> NativeDiagnostics::WorldGetMeshEntities(const ::World& world)
    {
        return CollectEntities<MeshRenderer>(world);
    }

    void NativeDiagnostics::WorldSetParent(::World& world, uint32_t childId, uint32_t parentId)
    {
        if (world.SetParent(static_cast<EntityID>(childId), static_cast<EntityID>(parentId)) &&
            WorldHasMesh(world, childId))
        {
            world.GetComponent<MeshRenderer>(static_cast<EntityID>(childId))->worldMatrixDirty = true;
        }
    }

    bool NativeDiagnostics::WorldGetWorldMatrix(::World& world, uint32_t entityId, float outRowMajor4x4[16])
    {
        const auto* transform = ReadComponent<Transform>(world, entityId);
        if (!transform || !outRowMajor4x4)
        {
            return false;
        }
        DirectX::XMFLOAT4X4 matrix;
        DirectX::XMStoreFloat4x4(&matrix, transform->GetWorldMatrix(world.GetRegistry()));
        std::memcpy(outRowMajor4x4, matrix.m, sizeof(float) * 16);
        return true;
    }

    void NativeDiagnostics::WorldSetActive(::World& world, uint32_t entityId, bool active)
    {
        if (auto* component = EnsureComponent<ActiveComponent>(world, entityId))
        {
            component->active = active;
        }
    }

    bool NativeDiagnostics::WorldIsActive(const ::World& world, uint32_t entityId)
    {
        if (const auto* component = ReadComponent<ActiveComponent>(world, entityId))
        {
            return component->active;
        }
        return WorldIsEntityValid(world, entityId);
    }

    void NativeDiagnostics::WorldSetNetworkIdentity(::World& world, uint32_t entityId, uint32_t networkId,
                                                    uint32_t ownerClientId, bool isLocalAuthority,
                                                    bool replicateTransform, bool replicateHealth)
    {
        if (auto* identity = EnsureComponent<NetworkIdentity>(world, entityId))
        {
            *identity = {networkId, ownerClientId, isLocalAuthority, replicateTransform, replicateHealth};
        }
    }

    bool NativeDiagnostics::WorldGetNetworkIdentity(const ::World& world, uint32_t entityId, uint32_t& outNetworkId,
                                                    uint32_t& outOwnerClientId, bool& outIsLocalAuthority)
    {
        const auto* identity = ReadComponent<NetworkIdentity>(world, entityId);
        if (!identity)
        {
            return false;
        }
        outNetworkId = identity->networkID;
        outOwnerClientId = identity->ownerClientID;
        outIsLocalAuthority = identity->isLocalAuthority;
        return true;
    }

    std::vector<uint32_t> NativeDiagnostics::WorldGetHealthEntities(const ::World& world)
    {
        return CollectEntities<HealthComponent>(world);
    }

    std::vector<uint32_t> NativeDiagnostics::WorldGetReplicatedHealthEntities(const ::World& world)
    {
        return CollectEntities<HealthComponent, NetworkIdentity>(world);
    }

    void* NativeDiagnostics::WorldEnsureCustomPodPtr(::World& world, uint32_t entityId, std::string_view typeKey,
                                                     std::size_t sizeBytes)
    {
        if (!sizeBytes || typeKey.empty())
        {
            return nullptr;
        }
        auto* pods = EnsureComponent<CustomPods>(world, entityId);
        if (!pods)
        {
            return nullptr;
        }
        const std::string key(typeKey);
        if (auto it = pods->slots.find(key); it != pods->slots.end())
        {
            return it->second.first == sizeBytes ? it->second.second.get() : nullptr;
        }

        // Allocate each slot independently so registry moves and map rehashes preserve pointers.
        std::shared_ptr<void> storage(::operator new(sizeBytes, std::align_val_t{alignof(std::max_align_t)}),
                                      [](void* p)
                                      { ::operator delete(p, std::align_val_t{alignof(std::max_align_t)}); });
        std::memset(storage.get(), 0, sizeBytes);
        return pods->slots.emplace(key, std::make_pair(sizeBytes, std::move(storage))).first->second.second.get();
    }

    const void* NativeDiagnostics::WorldTryGetCustomPodConstPtr(const ::World& world, uint32_t entityId,
                                                                std::string_view typeKey, std::size_t sizeBytes)
    {
        const auto* pods = ReadComponent<CustomPods>(world, entityId);
        if (!pods)
        {
            return nullptr;
        }
        const auto it = pods->slots.find(std::string(typeKey));
        return it != pods->slots.end() && it->second.first == sizeBytes ? it->second.second.get() : nullptr;
    }

    void* NativeDiagnostics::WorldTryGetCustomPodPtr(::World& world, uint32_t entityId, std::string_view typeKey,
                                                     std::size_t sizeBytes)
    {
        return const_cast<void*>(WorldTryGetCustomPodConstPtr(world, entityId, typeKey, sizeBytes));
    }

    bool NativeDiagnostics::WorldHasCustomPod(const ::World& world, uint32_t entityId, std::string_view typeKey,
                                              std::size_t sizeBytes)
    {
        return WorldTryGetCustomPodConstPtr(world, entityId, typeKey, sizeBytes) != nullptr;
    }

    void NativeDiagnostics::WorldRemoveCustomPod(::World& world, uint32_t entityId, std::string_view typeKey)
    {
        if (!WorldIsEntityValid(world, entityId))
        {
            return;
        }
        if (auto* pods = world.GetComponent<CustomPods>(static_cast<EntityID>(entityId)))
        {
            pods->slots.erase(std::string(typeKey));
        }
    }
} // namespace Spark
