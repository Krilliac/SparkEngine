/**
 * @file EngineSdkServices.cpp
 * @brief Resolve public module services from this context's current registry.
 */
#include <bit>
#include "EngineContext.h"
#include "Audio/MusicManager.h"
#include "Audio/AudioEngine.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/Persistence/AsyncDatabase.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Core/RuntimePackage.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Game/TemplateRuntime.h"
#include "Game/PlaySceneSync.h"
#include "Game/PlayScriptWatch.h"
#include "Game/PlayPacing.h"
#include "Game/PlayScriptBindings.h"
#include "Engine/Scripting/AngelScriptEngine.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
// TemplateRuntime uses the global World type before Spark::World is declared.
#include "Engine/World/WorldOriginSystem.h"
#include "Graphics/ProjectAssetPath.h"
#include "Graphics/WeatherSystem.h"
#include "Utils/SaveFileDurability.h"
#include <Spark/IStateValidation.h>
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <future>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

Spark::ISaveService* EngineContext::GetSaveService()
{
    return GetSaveSystem();
}

Spark::Audio::IMusicService* EngineContext::GetMusicService()
{
    return GetMusic();
}

Spark::IDialogueService* EngineContext::GetDialogueService()
{
    return GetDialogue();
}

Spark::IDestructionService* EngineContext::GetDestructionService()
{
    return GetDestruction();
}

Spark::IReplayService* EngineContext::GetReplayService()
{
    return GetReplay();
}

Spark::Cinematic::ISequenceService* EngineContext::GetSequenceService()
{
    return GetCinematic();
}

namespace
{
    using Spark::InvalidTemplateEntity;
    using Spark::InvalidTemplateSceneSession;
    using Spark::TemplateColorRgba;
    using Spark::TemplateEntityId;
    using Spark::TemplateSceneSessionId;
    using Spark::TemplateSpriteUvRect;
    using Spark::TemplateTransform;
    namespace Templates = Spark::Templates;
    namespace fs = std::filesystem;

    // Resolve both the lexical name and the physical target below the project.
    // LoadWorld may also open a previous-good image alongside the primary file.
    bool IsProjectFile(const fs::path& root, const fs::path& path)
    {
        std::error_code ec;
        const auto resolved = fs::weakly_canonical(path, ec);
        if (ec)
        {
            return false;
        }
        const auto relative = resolved.lexically_relative(root);
        return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
    }

    bool IsFinite(const TemplateTransform& t)
    {
        return std::isfinite(t.posX) && std::isfinite(t.posY) && std::isfinite(t.posZ) && std::isfinite(t.rotX) &&
               std::isfinite(t.rotY) && std::isfinite(t.rotZ) && std::isfinite(t.scaleX) && std::isfinite(t.scaleY) &&
               std::isfinite(t.scaleZ);
    }

    void AssignTransform(Transform& target, const TemplateTransform& t)
    {
        target.position = {t.posX, t.posY, t.posZ};
        target.rotation = {t.rotX, t.rotY, t.rotZ};
        target.scale = {t.scaleX, t.scaleY, t.scaleZ};
    }

    // Keep the member lookup dependent until the matching renderer ships.
    template <typename Renderer> void ApplyTint(Renderer& mesh, const TemplateColorRgba& tint)
    {
        if constexpr (requires(Renderer& r) { r.baseColorTint; })
        {
            mesh.baseColorTint = {tint.r, tint.g, tint.b, tint.a};
        }
    }

    struct TemplateSessionOwnerTag
    {
        uint64_t sessionNonce = 0;
        EntityID playSceneSource = entt::null;
    };

    uint64_t NextTemplateSessionNonce()
    {
        static std::atomic<uint64_t> counter{0};
        return counter.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    struct TemplateSession
    {
        explicit TemplateSession(std::string_view module) : name(module), sessionNonce(NextTemplateSessionNonce()) {}

        std::string name;
        uint64_t sessionNonce = 0;
        std::string projectRootUtf8;
        Templates::TemplateRuntimeScene scene;
        std::unique_ptr<Templates::PlaySceneSync> playScene;
        World* liveWorld = nullptr;
        std::unique_ptr<Spark::WorldMeshCache> liveCache;
        GraphicsEngine* cacheOwner = nullptr;
        float aspect = 16.0f / 9.0f;
        std::unordered_set<TemplateEntityId> owned;

        World* GetWorld() { return liveWorld ? liveWorld : scene.GetWorld(); }
        const World* GetWorld() const { return liveWorld ? liveWorld : scene.GetWorld(); }

        bool OwnsInWorld(const World* world, TemplateEntityId id) const
        {
            if (!world || !owned.contains(id))
            {
                return false;
            }
            const auto entity = static_cast<EntityID>(id);
            const auto& registry = world->GetRegistry();
            if (!registry.valid(entity))
            {
                return false;
            }
            const auto* tag = registry.try_get<TemplateSessionOwnerTag>(entity);
            return tag && tag->sessionNonce == sessionNonce;
        }

        bool Owns(TemplateEntityId id) const { return OwnsInWorld(GetWorld(), id); }

        void TagOwnedEntity(World& world, EntityID entity, EntityID playSceneSource = entt::null) const
        {
            world.GetRegistry().emplace_or_replace<TemplateSessionOwnerTag>(
                entity, TemplateSessionOwnerTag{sessionNonce, playSceneSource});
        }

        ~TemplateSession()
        {
            // The bridge retires file-backed entities in reverse creation order. Any remaining
            // tagged IDs belong to props, cameras and sprites created through this session; an
            // in-place registry reload strips TemplateSessionOwnerTag so recycled IDs are untouched.
            auto* world = GetWorld();
            scene.Unload();
            if (world)
            {
                for (const auto id : owned)
                {
                    if (OwnsInWorld(world, id))
                    {
                        world->DestroyEntity(static_cast<EntityID>(id));
                    }
                }
            }
        }

        template <class T> T* Get(TemplateEntityId id)
        {
            auto* world = GetWorld();
            if (!Owns(id))
            {
                return nullptr;
            }
            return world->GetComponent<T>(static_cast<EntityID>(id));
        }

        EntityID Create(std::string_view entityName, const TemplateTransform& transform)
        {
            auto* world = GetWorld();
            const auto entity = world->CreateEntity(std::string(entityName));
            TagOwnedEntity(*world, entity);
            owned.insert(static_cast<TemplateEntityId>(entity));
            AssignTransform(world->AddComponent<Transform>(entity), transform);
            return entity;
        }

        bool Load(EngineContext& context, const char* const* paths, size_t count)
        {
            auto* world = context.GetWorld();
            if (!world || !paths || !count || GetWorld())
            {
                return false;
            }

            std::error_code ec;
            const auto root = fs::current_path(ec);
            if (ec)
            {
                return false;
            }
            const auto canonicalRoot = fs::canonical(root, ec);
            if (ec)
            {
                return false;
            }

            // Append runs synchronously on the game thread. Compare complete versioned
            // IDs, including unnamed entities and recycled slots, never names or indices.
            auto& entities = world->GetRegistry().storage<entt::entity>();
            std::unordered_set<TemplateEntityId> existing;
            for (auto&& [id] : entities.each())
            {
                existing.insert(static_cast<TemplateEntityId>(id));
            }

            const auto accept = [&](const Templates::TemplateRuntimeScene& staged)
            {
                bool hasCamera = false;
                for (auto&& [id] : entities.each())
                {
                    const auto raw = static_cast<TemplateEntityId>(id);
                    if (existing.contains(raw))
                    {
                        continue;
                    }
                    owned.insert(raw);
                    if (staged.Get<::Camera>(raw) && staged.Get<::Transform>(raw))
                    {
                        hasCamera = true;
                    }
                }
                if (!hasCamera)
                {
                    owned.clear();
                }
                else
                {
                    for (const auto raw : owned)
                    {
                        TagOwnedEntity(*world, static_cast<EntityID>(raw));
                    }
                }
                return hasCamera;
            };

            for (size_t i = 0; i < count; ++i)
            {
                if (!paths[i] || !*paths[i])
                {
                    continue;
                }
                const std::string_view utf8(paths[i]);
                fs::path relative;
                try
                {
                    relative = std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
                }
                catch (const std::system_error&)
                {
                    continue;
                }
                if (relative.has_root_path() || relative.extension() != ".sparkscene" ||
                    std::ranges::find(relative, "..") != relative.end())
                {
                    continue;
                }

                const auto candidate = root / relative;
                auto backup = candidate;
                backup += ".bak";
                if (!fs::is_regular_file(candidate, ec) || !IsProjectFile(canonicalRoot, candidate) ||
                    !IsProjectFile(canonicalRoot, backup))
                {
                    continue;
                }
                if (scene.Load(&context, name, {relative}, accept))
                {
                    const auto utf8Root = scene.GetProjectRoot().generic_u8string();
                    projectRootUtf8.assign(reinterpret_cast<const char*>(utf8Root.data()), utf8Root.size());
                    return true;
                }
            }
            return false;
        }
    };

    // The template service owns both this binding and the session it points to.
    // Keep this private to the host so the installed SDK vtable stays unchanged.
    struct PlaySceneBinding
    {
        fs::path path, root;
        Spark::Templates::PlayScriptWatch scripts;
        Spark::Templates::PlayPacing pacing;
        Spark::Templates::PlayScriptBindings bindings;
        TemplateSession* owner = nullptr;
        bool standalone = false;
        bool runScripts = false;
        bool warned = false;
    };
} // namespace

bool Spark::ConfigurePlayScene(EngineContext& context, const std::string& pathUtf8, bool standalone, bool runScripts)
{
    context.GetTemplateSceneService();
    auto* binding = context.GetSystem<PlaySceneBinding>();
    if (!binding || binding->owner || pathUtf8.empty() || pathUtf8.find('\0') != std::string::npos)
    {
        return false;
    }
    std::error_code ec;
    const auto cwd = fs::current_path(ec);
    if (ec)
    {
        return false;
    }
    const auto root = fs::canonical(cwd, ec);
    if (ec)
    {
        return false;
    }
    try
    {
        const auto path = fs::u8path(pathUtf8);
        const auto candidate = path.is_absolute() ? path : root / path;
        if (path.extension() != ".sparkscene" || SaveFileDurability::HasUnsafePathComponents(candidate, true) ||
            SaveFileDurability::PathContainsLinkOrReparseEscape(candidate) || !IsProjectFile(root, candidate) ||
            !fs::is_regular_file(candidate, ec))
        {
            return false;
        }
        binding->standalone = standalone;
        binding->runScripts = standalone && runScripts;
        binding->path = candidate;
        binding->root = root;
        binding->scripts = {};
        binding->pacing = {};
        binding->warned = false;
        return true;
    }
    catch (const std::system_error&)
    {
        return false;
    }
}

bool Spark::IsPlaySceneActive(EngineContext& context)
{
    const auto* binding = context.GetSystem<PlaySceneBinding>();
    return binding && binding->owner && binding->owner->GetWorld() == context.GetWorld();
}

bool Spark::IsStandaloneSceneReady(EngineContext& context)
{
    const auto* binding = context.GetSystem<PlaySceneBinding>();
    return binding && binding->standalone && IsPlaySceneActive(context) &&
           (!binding->runScripts || binding->bindings.ReadyForExport());
}

bool Spark::PollPlayScene(EngineContext& context)
{
    auto* binding = context.GetSystem<PlaySceneBinding>();
    if (!binding || binding->path.empty())
    {
        return false;
    }
    try
    {
        if (!binding->standalone)
        {
            binding->pacing.Tick(binding->path);
        }
    }
    catch (const std::system_error& error)
    {
        SPARK_LOG_WARN(LogCategory::Game, "Frame sampling paused: %s", error.what());
    }
    if (!binding->owner)
    {
        if (!binding->warned)
        {
            SPARK_LOG_WARN(LogCategory::Game, "[-playScene] Module did not open a template scene; "
                                              "gameplay continues without editor synchronization");
        }
        binding->warned = true;
        return false;
    }
    auto& owner = *binding->owner;
    if (owner.GetWorld() != context.GetWorld())
    {
        return false;
    }
    // A published game consumes its saved scene once. It never reads editor control files.
    if (binding->standalone && !binding->runScripts)
    {
        return false;
    }
    const bool changed = !binding->standalone && owner.playScene->Refresh(owner);
    try
    {
        binding->bindings.Poll(
            context.GetScriptEngine(), binding->root, binding->path, owner,
            [](const TemplateSession& session, EntityID entity)
            {
                return session.Owns(static_cast<uint32_t>(entity)) &&
                       session.GetWorld()->GetRegistry().get<TemplateSessionOwnerTag>(entity).playSceneSource !=
                           entt::null;
            },
            binding->scripts, std::chrono::steady_clock::now(), binding->standalone);
    }
    catch (const std::system_error& error)
    {
        SPARK_LOG_WARN(LogCategory::Game, "Script binding paused: %s", error.what());
    }
    return changed;
}

class EngineContext::TemplateSceneService final : public SceneAdapter
{
  public:
    explicit TemplateSceneService(EngineContext& context) : m_context(context)
    {
        m_context.RegisterSystem(&m_playScene);
    }

    ~TemplateSceneService() override { m_context.RegisterSystem<PlaySceneBinding>(nullptr); }

    void DetachWorld() override
    {
        m_playScene.bindings.Reset(m_context.GetScriptEngine());
        m_playScene.owner = nullptr;
        std::erase_if(m_sessions, [](const auto& entry) { return entry.second.GetWorld() != nullptr; });
    }

    TemplateSceneSessionId OpenSession(std::string_view moduleName) override
    {
        if (moduleName.empty() || moduleName.find_first_of("\r\n") != std::string_view::npos)
        {
            return InvalidTemplateSceneSession;
        }
        while (!m_next || m_sessions.contains(m_next))
        {
            ++m_next;
        }
        const auto id = m_next++;
        m_sessions.try_emplace(id, moduleName);
        return id;
    }

    bool LoadSceneFromCandidates(TemplateSceneSessionId session, const char* const* paths, size_t count) override
    {
        const auto it = m_sessions.find(session);
        if (it == m_sessions.end())
        {
            return false;
        }
        auto& active = it->second;
        if (m_playScene.path.empty() || m_playScene.owner)
        {
            return active.Load(m_context, paths, count);
        }

        // An explicit editor snapshot replaces the starter's candidate list. Never
        // append the default level underneath it, or load a fallback on failure.
        std::error_code ec;
        const auto root = fs::current_path(ec);
        if (ec || !paths || !count || active.GetWorld() || !m_context.GetWorld())
        {
            return false;
        }
        auto sync = std::make_unique<Templates::PlaySceneSync>(m_playScene.path);
        active.liveWorld = m_context.GetWorld();
        if (!sync->Refresh(active))
        {
            active.liveWorld = nullptr;
            return false;
        }
        active.playScene = std::move(sync);
        const auto utf8 = root.generic_u8string();
        active.projectRootUtf8.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        m_playScene.owner = &active;
        Templates::EmitLiveSmokeEvidence(active.name, root, m_playScene.path, active.owned.size());
        return true;
    }

    void CloseSession(TemplateSceneSessionId session) override
    {
        if (const auto it = m_sessions.find(session); it != m_sessions.end())
        {
            if (m_playScene.owner == &it->second)
            {
                m_playScene.bindings.Reset(m_context.GetScriptEngine());
                m_playScene.owner = nullptr;
            }
            m_sessions.erase(it);
        }
    }
    bool IsSessionActive(TemplateSceneSessionId session) const override { return Active(session) != nullptr; }

    size_t GetOwnedEntityCount(TemplateSceneSessionId session) const override
    {
        auto* active = Active(session);
        if (!active)
        {
            return 0;
        }
        return static_cast<size_t>(
            std::ranges::count_if(active->owned, [&](TemplateEntityId id) { return active->Owns(id); }));
    }

    TemplateEntityId FindEntity(TemplateSceneSessionId session, std::string_view name) const override
    {
        auto* active = Active(session);
        if (active)
        {
            for (const auto id : active->owned)
            {
                if (const auto* named = active->Get<NameComponent>(id); named && named->name == name)
                {
                    return id;
                }
            }
        }
        return InvalidTemplateEntity;
    }

    bool HasTransform(TemplateSceneSessionId session, TemplateEntityId id) const override
    {
        return Get<::Transform>(session, id) != nullptr;
    }
    bool HasCamera(TemplateSceneSessionId session, TemplateEntityId id) const override
    {
        return Get<::Camera>(session, id) != nullptr;
    }
    bool HasMeshRenderer(TemplateSceneSessionId session, TemplateEntityId id) const override
    {
        return Get<::MeshRenderer>(session, id) != nullptr;
    }
    bool HasLight(TemplateSceneSessionId session, TemplateEntityId id) const override
    {
        return Get<::LightComponent>(session, id) != nullptr;
    }

    bool GetTransform(TemplateSceneSessionId session, TemplateEntityId id, TemplateTransform& out) const override
    {
        const auto* t = Get<::Transform>(session, id);
        if (!t)
        {
            return false;
        }
        out = {t->position.x, t->position.y, t->position.z, t->rotation.x, t->rotation.y,
               t->rotation.z, t->scale.x,    t->scale.y,    t->scale.z};
        return true;
    }

    bool SetTransform(TemplateSceneSessionId session, TemplateEntityId id, const TemplateTransform& t) override
    {
        auto* transform = GetMutable<Transform>(session, id);
        if (!transform || !IsFinite(t))
        {
            return false;
        }
        AssignTransform(*transform, t);
        if (auto* mesh = GetMutable<MeshRenderer>(session, id))
        {
            mesh->worldMatrixDirty = true;
        }
        return true;
    }

    TemplateEntityId CreateHudSprite(TemplateSceneSessionId session, std::string_view name, std::string_view texture,
                                     const TemplateSpriteUvRect& uv, const TemplateColorRgba& tint) override
    {
        auto* active = Active(session);
        if (!active)
        {
            return InvalidTemplateEntity;
        }
        const auto entity = active->Create(name, {0, 0, 0, 0, 0, 0, 1, 1, 1});
        auto& sprite = active->GetWorld()->AddComponent<SpriteRenderer>(entity);
        sprite.texturePath = texture;
        sprite.sourceRect = {uv.u0, uv.v0, uv.u1, uv.v1};
        sprite.color = {tint.r, tint.g, tint.b, tint.a};
        sprite.textureWidth = static_cast<int>(Spark::TemplateRuntimeSheetSize);
        sprite.textureHeight = sprite.textureWidth;
        sprite.pixelsPerUnit = Spark::TemplateRuntimeSheetCellSize;
        sprite.sortingLayer = 100;
        return static_cast<TemplateEntityId>(entity);
    }

    bool PlaceHudSprite(TemplateSceneSessionId session, TemplateEntityId camera, TemplateEntityId sprite, float right,
                        float up, float distance, float width, float height) override
    {
        auto* active = Active(session);
        if (!active || !active->Get<::Camera>(camera) || !active->Get<::Transform>(camera) ||
            !active->Get<::SpriteRenderer>(sprite) || !active->Get<::Transform>(sprite))
        {
            return false;
        }
        if (active->liveWorld)
        {
            using DirectX::XMConvertToRadians;
            using DirectX::XMFLOAT3;
            using DirectX::XMLoadFloat3;
            using DirectX::XMMatrixRotationRollPitchYaw;
            using DirectX::XMStoreFloat3;
            using DirectX::XMVector3TransformNormal;
            using DirectX::XMVectorAdd;
            using DirectX::XMVectorSet;
            const auto& t = *active->Get<Transform>(camera);
            const auto rotation = XMMatrixRotationRollPitchYaw(
                XMConvertToRadians(t.rotation.x), XMConvertToRadians(t.rotation.y), XMConvertToRadians(t.rotation.z));
            const auto offset = XMVector3TransformNormal(XMVectorSet(right, up, distance, 0), rotation);
            XMFLOAT3 pos;
            XMStoreFloat3(&pos, XMVectorAdd(XMLoadFloat3(&t.position), offset));
            return SetTransform(session, sprite,
                                {pos.x, pos.y, pos.z, t.rotation.x, t.rotation.y, t.rotation.z,
                                 std::max(width, 0.0001f), std::max(height, 0.0001f), 1});
        }
        active->scene.PlaceHud(camera, sprite, right, up, distance, width, height);
        return true;
    }

    void ResizeViewport(TemplateSceneSessionId session, int width, int height) override
    {
        if (auto* active = Active(session))
        {
            if (width > 0 && height > 0)
            {
                active->aspect = static_cast<float>(width) / static_cast<float>(height);
            }
            active->scene.Resize(width, height);
        }
    }

    void RenderSession(TemplateSceneSessionId session, TemplateEntityId camera) override
    {
        auto* active = Active(session);
        auto* graphics = m_context.GetGraphics();
        const auto* lens = Get<Camera>(session, camera);
        const auto* transform = Get<Transform>(session, camera);
        if (!active || !graphics || !lens || !transform)
        {
            return;
        }
        if (!active->liveWorld)
        {
            if (active->scene.GetGraphics() == graphics)
            {
                active->scene.Render(camera);
            }
            return;
        }

        // The host presents unattended live worlds. Allocate a cache only for explicit render calls.
        if (active->cacheOwner != graphics)
        {
            active->liveCache = std::make_unique<Spark::WorldMeshCache>();
            active->cacheOwner = graphics;
        }
        if (graphics->GetWindowWidth() > 0 && graphics->GetWindowHeight() > 0)
        {
            active->aspect =
                static_cast<float>(graphics->GetWindowWidth()) / static_cast<float>(graphics->GetWindowHeight());
        }
        using DirectX::XMConvertToRadians;
        using DirectX::XMLoadFloat3;
        using DirectX::XMMatrixLookAtLH;
        using DirectX::XMMatrixPerspectiveFovLH;
        using DirectX::XMMatrixRotationRollPitchYaw;
        using DirectX::XMVector3TransformNormal;
        using DirectX::XMVectorAdd;
        using DirectX::XMVectorSet;
        const auto& angles = transform->rotation;
        const auto rotation = XMMatrixRotationRollPitchYaw(XMConvertToRadians(angles.x), XMConvertToRadians(angles.y),
                                                           XMConvertToRadians(angles.z));
        const auto eye = XMLoadFloat3(&transform->position);
        const auto forward = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), rotation);
        const auto up = XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), rotation);
        const auto view = XMMatrixLookAtLH(eye, XMVectorAdd(eye, forward), up);
        const auto projection =
            XMMatrixPerspectiveFovLH(XMConvertToRadians(lens->fov), active->aspect, lens->nearPlane, lens->farPlane);
        graphics->BeginFrame();
        Spark::RenderWorldBasic(*active->liveWorld, *graphics, *active->liveCache, view, projection,
                                active->projectRootUtf8);
        graphics->EndFrame();
    }

    bool IsKeyDown(int virtualKey) const override
    {
        const auto* input = m_context.GetInput();
        return input && virtualKey >= 0 && input->IsKeyDown(virtualKey);
    }

    bool HasCharacterController(TemplateSceneSessionId session, TemplateEntityId id) const override
    {
        return Get<::CharacterControllerComponent>(session, id) != nullptr;
    }

    bool GetCharacterMoveSpeed(TemplateSceneSessionId session, TemplateEntityId id, float& outMoveSpeed) const override
    {
        const auto* cc = Get<::CharacterControllerComponent>(session, id);
        if (!cc || !std::isfinite(cc->moveSpeed))
        {
            return false;
        }
        outMoveSpeed = cc->moveSpeed;
        return true;
    }

    bool SetEntityVisible(TemplateSceneSessionId session, TemplateEntityId id, bool visible) override
    {
        auto* mesh = GetMutable<::MeshRenderer>(session, id);
        auto* sprite = GetMutable<::SpriteRenderer>(session, id);
        if (mesh)
        {
            mesh->visible = visible;
        }
        if (sprite)
        {
            sprite->visible = visible;
        }
        return mesh || sprite;
    }

    bool SetEntityEmissive(TemplateSceneSessionId session, TemplateEntityId id, float emissive) override
    {
        auto* mesh = GetMutable<::MeshRenderer>(session, id);
        if (!mesh || !std::isfinite(emissive))
        {
            return false;
        }
        mesh->emissive = std::max(0.0f, emissive);
        return true;
    }

    bool SetSpriteUvRect(TemplateSceneSessionId session, TemplateEntityId id, const TemplateSpriteUvRect& uv) override
    {
        auto* sprite = GetMutable<::SpriteRenderer>(session, id);
        if (!sprite || !std::isfinite(uv.u0) || !std::isfinite(uv.v0) || !std::isfinite(uv.u1) || !std::isfinite(uv.v1))
        {
            return false;
        }
        sprite->sourceRect = {uv.u0, uv.v0, uv.u1, uv.v1};
        return true;
    }

    bool SetSpriteColor(TemplateSceneSessionId session, TemplateEntityId id, const TemplateColorRgba& tint) override
    {
        auto* sprite = GetMutable<::SpriteRenderer>(session, id);
        if (!sprite || !std::isfinite(tint.r) || !std::isfinite(tint.g) || !std::isfinite(tint.b) ||
            !std::isfinite(tint.a))
        {
            return false;
        }
        sprite->color = {tint.r, tint.g, tint.b, tint.a};
        return true;
    }

    bool SetSpriteMetrics(TemplateSceneSessionId session, TemplateEntityId id, int textureWidth, int textureHeight,
                          float pixelsPerUnit, int sortingLayer) override
    {
        auto* sprite = GetMutable<::SpriteRenderer>(session, id);
        if (!sprite || textureWidth <= 0 || textureHeight <= 0 || !std::isfinite(pixelsPerUnit) ||
            pixelsPerUnit <= 0.0f)
        {
            return false;
        }
        sprite->textureWidth = textureWidth;
        sprite->textureHeight = textureHeight;
        sprite->pixelsPerUnit = pixelsPerUnit;
        sprite->sortingLayer = sortingLayer;
        return true;
    }

    std::string_view GetProjectRootUtf8(TemplateSceneSessionId session) const override
    {
        auto* active = Active(session);
        return active ? std::string_view(active->projectRootUtf8) : std::string_view{};
    }

    bool WasKeyPressed(int virtualKey) const override
    {
        const auto* input = m_context.GetInput();
        return input && virtualKey >= 0 && input->WasKeyPressed(virtualKey);
    }

    bool IsMouseButtonDown(int button) const override
    {
        const auto* input = m_context.GetInput();
        return input && button >= 0 && button < 3 && input->IsMouseButtonDown(button);
    }

    bool WasMouseButtonPressed(int button) const override
    {
        const auto* input = m_context.GetInput();
        return input && button >= 0 && button < 3 && input->WasMouseButtonPressed(button);
    }

    void GetMouseDelta(int& outDx, int& outDy) const override
    {
        outDx = 0;
        outDy = 0;
        if (auto* input = m_context.GetInput())
        {
            const auto delta = input->GetMouseDelta();
            outDx = delta.x;
            outDy = delta.y;
        }
    }

    void SetMouseCaptured(bool captured) override
    {
        if (auto* input = m_context.GetInput())
        {
            input->CaptureMouse(captured);
        }
    }

    bool IsMouseCaptured() const override
    {
        const auto* input = m_context.GetInput();
        return input && input->IsMouseCaptured();
    }

    TemplateSceneSessionId OpenLiveWorldSession(std::string_view moduleName) override
    {
        auto* world = m_context.GetWorld();
        std::error_code ec;
        const auto root = fs::current_path(ec);
        if (!world || ec)
        {
            return InvalidTemplateSceneSession;
        }
        const auto id = OpenSession(moduleName);
        if (id != InvalidTemplateSceneSession)
        {
            auto& session = m_sessions.at(id);
            std::string resolvedRoot =
                Spark::ResolveModuleProjectRoot(root, Spark::RuntimePackage::GetExecutableDirectory());
            if (!resolvedRoot.empty())
            {
                session.projectRootUtf8 = std::move(resolvedRoot);
            }
            else
            {
                const auto utf8 = root.generic_u8string();
                session.projectRootUtf8.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
            }
            session.liveWorld = world;
        }
        return id;
    }

    TemplateEntityId CreateMeshProp(TemplateSceneSessionId session, std::string_view name,
                                    std::string_view meshAssetPath, const TemplateTransform& transform) override
    {
        auto* active = Active(session);
        if (!active || name.empty() || meshAssetPath.empty() || !IsFinite(transform))
        {
            return InvalidTemplateEntity;
        }
        const auto entity = active->Create(name, transform);
        auto& mesh = active->GetWorld()->AddComponent<MeshRenderer>(entity);
        mesh.meshPath = meshAssetPath;
        mesh.visible = true;
        mesh.worldMatrixDirty = true;
        return static_cast<TemplateEntityId>(entity);
    }

    bool SetMeshPropAsset(TemplateSceneSessionId session, TemplateEntityId entity,
                          std::string_view meshAssetPath) override
    {
        auto* mesh = GetMutable<MeshRenderer>(session, entity);
        if (!mesh || meshAssetPath.empty())
        {
            return false;
        }
        mesh->meshPath = meshAssetPath;
        mesh->worldMatrixDirty = true;
        return true;
    }

    bool SetEntityColorTint(TemplateSceneSessionId session, TemplateEntityId entity,
                            const TemplateColorRgba& tint) override
    {
        auto* mesh = GetMutable<MeshRenderer>(session, entity);
        if (!mesh || !std::isfinite(tint.r) || !std::isfinite(tint.g) || !std::isfinite(tint.b) ||
            !std::isfinite(tint.a))
        {
            return false;
        }
        ApplyTint(*mesh, tint);
        return true;
    }

    TemplateEntityId CreateMainCamera(TemplateSceneSessionId session, std::string_view name,
                                      const TemplateTransform& transform, float fovDegrees, float nearPlane,
                                      float farPlane) override
    {
        auto* active = Active(session);
        if (!active || name.empty() || !IsFinite(transform) || !(fovDegrees > 1.0f && fovDegrees < 179.0f) ||
            !(nearPlane > 0.0f && farPlane > nearPlane) || !std::isfinite(farPlane))
        {
            return InvalidTemplateEntity;
        }
        for (const auto id : active->owned)
        {
            if (auto* camera = active->Get<Camera>(id))
            {
                camera->isMainCamera = false;
            }
        }
        const auto entity = active->Create(name, transform);
        auto& camera = active->GetWorld()->AddComponent<Camera>(entity);
        camera.fov = fovDegrees;
        camera.nearPlane = nearPlane;
        camera.farPlane = farPlane;
        camera.isMainCamera = true;
        return static_cast<TemplateEntityId>(entity);
    }

    bool DestroyOwnedEntity(TemplateSceneSessionId session, TemplateEntityId entity) override
    {
        auto* active = Active(session);
        if (!active)
        {
            return false;
        }
        const bool stillOwned = active->Owns(entity);
        active->owned.erase(entity);
        if (!stillOwned)
        {
            return false;
        }
        auto& world = *active->GetWorld();
        const auto live = static_cast<EntityID>(entity);
        if (active->playScene)
        {
            const auto source = world.GetRegistry().get<TemplateSessionOwnerTag>(live).playSceneSource;
            if (source != entt::null)
            {
                active->playScene->OnGameplayDestroyed(source);
            }
        }
        world.DestroyEntity(live);
        return true;
    }

    bool AddBuiltinStateRule(std::string_view ruleName, std::string_view category, uint8_t severity,
                             Spark::BuiltinStateRuleKind kind) override
    {
        using Kind = Spark::BuiltinStateRuleKind;
        auto* rules = m_context.GetStateValidation();
        if (!rules || ruleName.empty() || category.empty() ||
            severity > static_cast<uint8_t>(Spark::StateViolationSeverity::Critical) ||
            kind > Kind::VisualScriptEntityHealthBounds)
        {
            return false;
        }
        const auto level = static_cast<Spark::StateViolationSeverity>(severity);
        return rules->AddRule(
            ruleName, category, level,
            [name = std::string(ruleName), level, kind](World& world, std::vector<Spark::StateViolation>& out)
            {
                const auto report = [&](EntityID entity, const char* message)
                { out.push_back({name, static_cast<uint32_t>(entity), message, level}); };
                if (kind == Kind::DeadEntityHasDynamicRigidBody || kind == Kind::DeadDynamicBodyHighSpeed)
                {
                    for (auto entity : world.GetEntitiesWith<HealthComponent, RigidBodyComponent>())
                    {
                        const auto& body = *world.GetComponent<RigidBodyComponent>(entity);
                        if (world.GetComponent<HealthComponent>(entity)->isDead &&
                            body.type == RigidBodyComponent::Type::Dynamic)
                        {
                            if (kind == Kind::DeadEntityHasDynamicRigidBody)
                            {
                                report(entity, "Dead entity has a dynamic rigid body");
                            }
                            else
                            {
                                const auto& v = body.linearVelocity;
                                const float speedSq = v.x * v.x + v.y * v.y + v.z * v.z;
                                if (body.mass > 0.0f && speedSq > 25.0f)
                                {
                                    report(entity, "Dead entity moving at high speed");
                                }
                            }
                        }
                    }
                    return;
                }
                if (kind == Kind::MaxHealthNonPositive || kind == Kind::HealthNegative ||
                    kind == Kind::VisualScriptEntityHealthBounds)
                {
                    for (auto entity : world.GetEntitiesWith<HealthComponent>())
                    {
                        const auto& health = *world.GetComponent<HealthComponent>(entity);
                        if (kind == Kind::MaxHealthNonPositive &&
                            (!std::isfinite(health.maxHealth) || health.maxHealth <= 0.0f))
                        {
                            report(entity, "maxHealth is not positive");
                        }
                        if (kind == Kind::HealthNegative && (!std::isfinite(health.health) || health.health < 0.0f))
                        {
                            report(entity, "health is negative");
                        }
                        if (kind == Kind::VisualScriptEntityHealthBounds)
                        {
                            const auto* entityName = world.GetComponent<NameComponent>(entity);
                            if (entityName && entityName->name.starts_with("VS_") &&
                                (!std::isfinite(health.health) || !std::isfinite(health.maxHealth) ||
                                 health.health < 0.0f || health.health > health.maxHealth))
                            {
                                report(entity, "Script entity health is non-finite or outside [0, maxHealth]");
                            }
                        }
                    }
                    return;
                }
                for (auto entity : world.GetEntitiesWith<AIComponent>())
                {
                    const auto& ai = *world.GetComponent<AIComponent>(entity);
                    if (kind == Kind::IdleAIHasTarget)
                    {
                        if (ai.state == AIComponent::State::Idle && ai.targetEntity != entt::null)
                        {
                            report(entity, "Idle AI still has a target");
                        }
                        continue;
                    }
                    const auto* health = world.GetComponent<HealthComponent>(entity);
                    if (!health || !health->isDead)
                    {
                        continue;
                    }
                    if (kind == Kind::DeadAIStillInCombat && ai.state == AIComponent::State::Combat)
                    {
                        report(entity, "Dead AI still in combat");
                    }
                    if (kind == Kind::DeadAIStillPatrolling && ai.state == AIComponent::State::Patrolling)
                    {
                        report(entity, "Dead NPC is still patrolling");
                    }
                    if (kind == Kind::DeadAIStillPatrollingOrAlert &&
                        (ai.state == AIComponent::State::Patrolling || ai.state == AIComponent::State::Alert))
                    {
                        report(entity, "Dead wildlife AI still patrolling/alert");
                    }
                    if (kind == Kind::DeadAIStillHasTarget && ai.targetEntity != entt::null)
                    {
                        report(entity, "Dead monster still has a target assigned");
                    }
                }
            });
    }

    bool SetTimeOfDay(float hour) override
    {
        auto* time = m_context.GetTimeOfDay();
        if (!time || !std::isfinite(hour) || hour < 0.0f || hour > 24.0f)
        {
            return false;
        }
        time->SetTimeOfDay(hour);
        return true;
    }

    bool ConfigureSaveSystem(std::string_view saveDirectory, int maxAutoSaves) override
    {
        auto* saves = m_context.GetSaveSystem();
        // Standalone startup owns both the player profile and disposable verification saves.
        const auto* scene = m_context.GetSystem<PlaySceneBinding>();
        if (!saves || saveDirectory.empty() || saveDirectory.contains('\0') || maxAutoSaves < 1 ||
            (scene && scene->standalone) || !saves->Initialize(std::string(saveDirectory)))
        {
            return false;
        }
        saves->SetMaxAutoSaves(maxAutoSaves);
        return true;
    }

    void StopReplayPlayback() override
    {
        if (auto* replay = m_context.GetReplay())
        {
            replay->StopPlayback();
        }
    }

    bool LoadLocalizationLanguage(std::string_view languageCode, std::string_view relativeFilePath) override
    {
        auto* localization = m_context.GetLocalization();
        if (!localization || languageCode.empty() || relativeFilePath.empty() || relativeFilePath.contains('\0'))
        {
            return false;
        }
        std::error_code ec;
        const auto root = fs::canonical(".", ec);
        fs::path path;
        try
        {
            path = std::u8string(reinterpret_cast<const char8_t*>(relativeFilePath.data()), relativeFilePath.size());
        }
        catch (const std::system_error&)
        {
            return false;
        }
        if (ec || path.has_root_path() || std::ranges::find(path, "..") != path.end() ||
            !IsProjectFile(root, root / path))
        {
            return false;
        }
        return localization->LoadLanguage(std::string(languageCode), std::string(relativeFilePath));
    }

    float GetTimeOfDay() const override
    {
        const auto* time = m_context.GetTimeOfDay();
        return time ? time->GetTimeOfDay() : -1.0f;
    }

    bool SetTimeOfDayScale(float timeScale, bool paused) override
    {
        auto* time = m_context.GetTimeOfDay();
        if (!time || !std::isfinite(timeScale) || timeScale < 0.0f)
        {
            return false;
        }
        time->SetTimeScale(timeScale);
        time->SetPaused(paused);
        return true;
    }

    std::string_view GetCurrentWeatherName() const override
    {
        const auto* weather = m_context.GetWeather();
        return weather ? Spark::WeatherSystem::GetWeatherTypeName(weather->GetCurrentState().type) : "n/a";
    }

    bool LoadSoundCue(std::string_view soundName, std::string_view filePathUtf8) override
    {
        return Spark::NativeDiagnostics::AudioLoadSound(m_context.GetAudio(), soundName, filePathUtf8);
    }

    void UnloadSoundCue(std::string_view soundName) override
    {
        Spark::NativeDiagnostics::AudioUnloadSound(m_context.GetAudio(), soundName);
    }

    bool PlaySoundEffect(std::string_view soundName, float volume, float pitch) override
    {
        auto* audio = m_context.GetAudio();
        return audio && !soundName.empty() && !soundName.contains('\0') && std::isfinite(volume) && volume >= 0.0f &&
               std::isfinite(pitch) && pitch > 0.0f &&
               audio->PlaySound(std::string(soundName), volume, pitch) != nullptr;
    }

    bool RegisterStreamingArea(uint32_t areaId, std::string_view areaName, const float boundsMin[3],
                               const float boundsMax[3], int priority, const char* const* meshPaths,
                               std::size_t meshCount, const char* const* texturePaths, std::size_t textureCount,
                               const char* const* audioPaths, std::size_t audioCount) override
    {
        return Spark::NativeDiagnostics::StreamingRegisterArea(&m_context, areaId, areaName, boundsMin, boundsMax,
                                                               priority, meshPaths, meshCount, texturePaths,
                                                               textureCount, audioPaths, audioCount);
    }

    void UnregisterStreamingArea(uint32_t areaId) override
    {
        Spark::NativeDiagnostics::StreamingUnregisterArea(&m_context, areaId);
    }

    // The service and its origin state belong to the context and run on the game thread.
    // Registry traversal borrows the world for this call. Only the standalone fallback owns a streaming tick.
    void UpdateStreamingFocus(float x, float y, float z, float deltaTime) override
    {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(deltaTime) ||
            deltaTime < 0.0f)
        {
            return;
        }
        auto* streaming = m_context.GetAreaStreaming();
        const bool fallback = streaming == nullptr;
        if (fallback)
        {
            streaming = &Spark::Streaming::SeamlessAreaManager::GetInstance();
        }
        // Streaming bounds use absolute coordinates, while entity transforms use the rebased local origin.
        const XMFLOAT3 focus{x, y, z};
        streaming->SetPlayerState(m_originSystem.LocalToAbsolute(focus), {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        if (fallback)
        {
            streaming->Update(deltaTime);
        }
        if (auto* world = m_context.GetWorld())
        {
            m_originSystem.Update(world->GetRegistry(), focus);
        }
    }

    void SetOriginRebasing(bool enabled, float thresholdMeters) override
    {
        m_originSystem.SetEnabled(enabled);
        if (std::isfinite(thresholdMeters) && thresholdMeters > 0.0f)
        {
            m_originSystem.SetRebasingThreshold(thresholdMeters);
        }
    }

  private:
    TemplateSession* Active(TemplateSceneSessionId id) const
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end() || !it->second.GetWorld() || it->second.GetWorld() != m_context.GetWorld())
        {
            return nullptr;
        }
        return &it->second;
    }

    template <class T> const T* Get(TemplateSceneSessionId session, TemplateEntityId id) const
    {
        auto* active = Active(session);
        return active ? active->Get<T>(id) : nullptr;
    }

    template <class T> T* GetMutable(TemplateSceneSessionId session, TemplateEntityId id)
    {
        auto* active = Active(session);
        return active ? active->Get<T>(id) : nullptr;
    }

    EngineContext& m_context;
    PlaySceneBinding m_playScene;
    Spark::World::WorldOriginSystem m_originSystem;
    TemplateSceneSessionId m_next = 1;
    mutable std::unordered_map<TemplateSceneSessionId, TemplateSession> m_sessions;
};

Spark::ITemplateSceneService* EngineContext::GetTemplateSceneService()
{
    if (!m_templateSceneService)
    {
        m_templateSceneService = std::make_unique<TemplateSceneService>(*this);
    }
    return m_templateSceneService.get();
}

namespace Spark
{
    // Host-owned handles. Creation/destruction, configuration and callback dispatch
    // stay on the game thread. The pool owns its worker threads and queued values.
    // Handles are neither copied nor moved across the SDK boundary.
    struct NativeAsyncDatabase
    {
        struct Completion
        {
            std::future<Persistence::QueryResult> future;
            NativeDbCallbackFn callback = nullptr;
            void* userData = nullptr;
        };
        Persistence::AsyncDatabasePool pool;
        std::vector<Completion> pending;
        std::shared_ptr<void> lifetime = std::make_shared<int>(0);

        void Track(std::future<Persistence::QueryResult> result, NativeDbCallbackFn callback, void* userData)
        {
            pending.push_back({std::move(result), callback, userData});
        }
    };

    struct NativeWorldOriginSystem
    {
        World::WorldOriginSystem system;
        float currentDistance = 0.0f;
    };

    namespace
    {
        NativeDbQueryResult ToNativeDbResult(Persistence::QueryResult result)
        {
            NativeDbQueryResult converted;
            converted.success = result.success;
            converted.errorMessage = std::move(result.errorMessage);
            converted.affectedRows = result.affectedRows;
            converted.lastInsertId = result.lastInsertId;
            converted.rows.reserve(result.rows.size());
            for (auto& row : result.rows)
            {
                converted.rows.push_back({std::move(row.columns)});
            }
            return converted;
        }

        std::vector<Persistence::PreparedStatementParam> ToDbParams(const std::vector<NativeDbValue>& params)
        {
            std::vector<Persistence::PreparedStatementParam> converted;
            converted.reserve(params.size());
            for (const auto& value : params)
            {
                converted.push_back({value});
            }
            return converted;
        }

        Persistence::Transaction ToDbTransaction(const NativeDbTransaction& transaction)
        {
            Persistence::Transaction converted;
            converted.queries.reserve(transaction.queries.size());
            for (const auto& [id, params] : transaction.queries)
            {
                converted.Append(id, ToDbParams(params));
            }
            return converted;
        }

        bool ValidBridgeString(std::string_view value)
        {
            return !value.empty() && !value.contains('\0');
        }

        std::filesystem::path BridgeUtf8Path(std::string_view value)
        {
            return {std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size())};
        }
    } // namespace

    NativeAsyncDatabase* NativeDiagnostics::DbCreate()
    {
        return new NativeAsyncDatabase;
    }

    void NativeDiagnostics::DbDestroy(NativeAsyncDatabase* db)
    {
        delete db;
    }

    bool NativeDiagnostics::DbOpen(NativeAsyncDatabase* db, std::string_view connectionString, std::size_t poolSize)
    {
        return db && ValidBridgeString(connectionString) && poolSize > 0 &&
               poolSize <= static_cast<std::size_t>(std::numeric_limits<int>::max()) &&
               db->pool.Open(std::string(connectionString), static_cast<int>(poolSize));
    }

    void NativeDiagnostics::DbClose(NativeAsyncDatabase* db)
    {
        if (db)
        {
            db->pool.Close();
            db->pending.clear();
        }
    }

    void NativeDiagnostics::DbDrain(NativeAsyncDatabase* db)
    {
        if (!db)
        {
            return;
        }
        const std::weak_ptr<void> lifetime = db->lifetime;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!lifetime.expired() && std::chrono::steady_clock::now() < deadline)
        {
            DbProcessCallbacks(db);
            if (lifetime.expired())
            {
                break;
            }
            if (db->pending.empty() && db->pool.GetPendingQueryCount() == 0)
            {
                break;
            }
            if (!db->pending.empty())
            {
                db->pending.front().future.wait_for(std::chrono::milliseconds(2));
            }
            else
            {
                std::this_thread::yield();
            }
        }
    }

    void NativeDiagnostics::DbProcessCallbacks(NativeAsyncDatabase* db)
    {
        if (!db)
        {
            return;
        }
        // A callback may enqueue more work or destroy the handle. Detach both
        // kinds of completions before dispatch and never revisit the handle.
        const std::weak_ptr<void> lifetime = db->lifetime;
        std::vector<NativeAsyncDatabase::Completion> ready;
        auto pending = db->pending.begin();
        for (auto it = db->pending.begin(); it != db->pending.end(); ++it)
        {
            if (it->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                ready.push_back(std::move(*it));
            }
            else
            {
                if (it != pending)
                {
                    *pending = std::move(*it);
                }
                ++pending;
            }
        }
        db->pending.erase(pending, db->pending.end());
        for (auto& completion : ready)
        {
            auto result = completion.future.get();
            if (!completion.callback)
            {
                continue;
            }
            if (lifetime.expired())
            {
                break;
            }
            completion.callback(ToNativeDbResult(std::move(result)), completion.userData);
        }
    }

    int NativeDiagnostics::DbGetPendingWrites(const NativeAsyncDatabase* db)
    {
        return db ? db->pool.GetPendingQueryCount() : 0;
    }

    void NativeDiagnostics::DbPrepareStatement(NativeAsyncDatabase* db, uint32_t stmtId, std::string_view sql)
    {
        if (db && ValidBridgeString(sql))
        {
            db->pool.PrepareStatement(stmtId, std::string(sql));
        }
    }

    NativeDbQueryResult NativeDiagnostics::DbSyncQuery(NativeAsyncDatabase* db, uint32_t stmtId,
                                                       const std::vector<NativeDbValue>& params)
    {
        if (!db)
        {
            NativeDbQueryResult result;
            result.errorMessage = "Database handle is null";
            return result;
        }
        return ToNativeDbResult(db->pool.SyncQuery(stmtId, ToDbParams(params)));
    }

    void NativeDiagnostics::DbAsyncQuery(NativeAsyncDatabase* db, uint32_t stmtId,
                                         const std::vector<NativeDbValue>& params, NativeDbCallbackFn callback,
                                         void* userData)
    {
        if (!db)
        {
            if (callback)
            {
                callback(DbSyncQuery(nullptr, stmtId, params), userData);
            }
            return;
        }
        db->Track(db->pool.AsyncQuery(stmtId, ToDbParams(params)), callback, userData);
    }

    bool NativeDiagnostics::DbSyncTransaction(NativeAsyncDatabase* db, const NativeDbTransaction& tx)
    {
        return db && db->pool.AsyncTransaction(ToDbTransaction(tx)).get().success;
    }

    void NativeDiagnostics::DbAsyncTransaction(NativeAsyncDatabase* db, const NativeDbTransaction& tx,
                                               NativeDbCallbackFn callback, void* userData)
    {
        if (!db)
        {
            if (callback)
            {
                callback(DbSyncQuery(nullptr, 0, {}), userData);
            }
            return;
        }
        db->Track(db->pool.AsyncTransaction(ToDbTransaction(tx)), callback, userData);
    }

    namespace
    {
        constexpr std::size_t kBorrowedAudioCompactionThreshold = 128;

        struct BorrowedAudioHandleEntry
        {
            ::AudioEngine* engine = nullptr;
            ::AudioSource* source = nullptr;
            uint32_t generation = 0;
        };

        struct BorrowedAudioHandleRegistry
        {
            std::mutex mutex;
            uintptr_t nextToken = 1;
            std::unordered_map<uintptr_t, BorrowedAudioHandleEntry> entries;
            std::unordered_set<const ::AudioEngine*> liveEngines;
        };

        BorrowedAudioHandleRegistry& AudioHandles()
        {
            static BorrowedAudioHandleRegistry registry;
            return registry;
        }

        void SweepDeadBorrowedAudioHandlesLocked(BorrowedAudioHandleRegistry& reg, const ::AudioEngine* callerEngine)
        {
            for (auto it = reg.entries.begin(); it != reg.entries.end();)
            {
                const ::AudioEngine* recordedEngine = it->second.engine;
                if (!recordedEngine || !reg.liveEngines.contains(recordedEngine) ||
                    (recordedEngine == callerEngine &&
                     recordedEngine->FindLiveSource(it->second.source, it->second.generation) == nullptr))
                {
                    it = reg.entries.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        uintptr_t AllocateBorrowedAudioTokenLocked(BorrowedAudioHandleRegistry& reg)
        {
            uintptr_t token = 0;
            do
            {
                token = reg.nextToken++;
            } while (token == 0 || reg.entries.contains(token));
            return token;
        }

        void* RegisterBorrowedAudioHandle(::AudioEngine* engine, ::AudioSource* source)
        {
            if (!engine || !source)
            {
                return nullptr;
            }
            const uint32_t generation = source->Generation;
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            reg.liveEngines.insert(engine);
            if (reg.entries.size() >= kBorrowedAudioCompactionThreshold)
            {
                SweepDeadBorrowedAudioHandlesLocked(reg, engine);
            }
            const uintptr_t token = AllocateBorrowedAudioTokenLocked(reg);
            reg.entries[token] = {engine, source, generation};
            static_assert(sizeof(uintptr_t) == sizeof(void*));
            return std::bit_cast<void*>(token);
        }

        bool LookupBorrowedAudioHandle(const void* handle, BorrowedAudioHandleEntry& outEntry)
        {
            if (!handle)
            {
                return false;
            }
            const auto token = std::bit_cast<uintptr_t>(handle);
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            const auto it = reg.entries.find(token);
            if (it == reg.entries.end())
            {
                return false;
            }
            if (!it->second.engine || !reg.liveEngines.contains(it->second.engine))
            {
                reg.entries.erase(it);
                return false;
            }
            outEntry = it->second;
            return true;
        }

        void EraseBorrowedAudioHandle(const void* handle)
        {
            if (!handle)
            {
                return;
            }
            const auto token = std::bit_cast<uintptr_t>(handle);
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            reg.entries.erase(token);
        }

        void EraseBorrowedAudioHandleIfMatches(const void* handle, const BorrowedAudioHandleEntry& expected)
        {
            if (!handle)
            {
                return;
            }
            const auto token = std::bit_cast<uintptr_t>(handle);
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            const auto it = reg.entries.find(token);
            if (it != reg.entries.end() && it->second.engine == expected.engine &&
                it->second.source == expected.source && it->second.generation == expected.generation)
            {
                reg.entries.erase(it);
            }
        }
    } // namespace

    namespace Detail
    {
        void PurgeBorrowedAudioHandlesForEngine(const ::AudioEngine* engine) noexcept
        {
            if (!engine)
            {
                return;
            }
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            reg.liveEngines.erase(engine);
            for (auto it = reg.entries.begin(); it != reg.entries.end();)
            {
                if (it->second.engine == engine)
                {
                    it = reg.entries.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        std::size_t GetBorrowedAudioHandleCount() noexcept
        {
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            return reg.entries.size();
        }

        std::size_t GetBorrowedAudioHandleCountForEngine(const ::AudioEngine* engine) noexcept
        {
            if (!engine)
            {
                return 0;
            }
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            std::size_t count = 0;
            for (const auto& [token, entry] : reg.entries)
            {
                (void)token;
                if (entry.engine == engine)
                {
                    ++count;
                }
            }
            return count;
        }

        std::size_t GetRegisteredBorrowedAudioEngineCount() noexcept
        {
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            return reg.liveEngines.size();
        }

        void SetNextBorrowedAudioHandleTokenForTesting(uintptr_t nextToken) noexcept
        {
            auto& reg = AudioHandles();
            std::lock_guard<std::mutex> lock(reg.mutex);
            reg.nextToken = nextToken;
        }
    } // namespace Detail

    // Audio handles encode an engine-validated (AudioEngine*, AudioSource*, Generation)
    // token so pool membership is checked before any AudioSource dereference.
    void* NativeDiagnostics::AudioPlaySound(::AudioEngine* audio, std::string_view name, float volume, float pitch,
                                            bool loop)
    {
        if (!audio || !ValidBridgeString(name) || !std::isfinite(volume) || volume < 0.0f || !std::isfinite(pitch) ||
            pitch <= 0.0f)
        {
            return nullptr;
        }
        return RegisterBorrowedAudioHandle(audio, audio->PlaySound(std::string(name), volume, pitch, loop));
    }

    void* NativeDiagnostics::AudioPlaySound3D(::AudioEngine* audio, std::string_view name, const float position[3],
                                              float volume, float pitch, bool loop)
    {
        if (!audio || !ValidBridgeString(name) || !position || !std::isfinite(position[0]) ||
            !std::isfinite(position[1]) || !std::isfinite(position[2]) || !std::isfinite(volume) || volume < 0.0f ||
            !std::isfinite(pitch) || pitch <= 0.0f)
        {
            return nullptr;
        }
        return RegisterBorrowedAudioHandle(
            audio, audio->PlaySound3D(std::string(name), {position[0], position[1], position[2]}, volume, pitch, loop));
    }

    void NativeDiagnostics::AudioStopSound(::AudioEngine* audio, void* sourceHandle)
    {
        BorrowedAudioHandleEntry entry{};
        if (!audio || !LookupBorrowedAudioHandle(sourceHandle, entry) || entry.engine != audio)
        {
            return;
        }
        (void)audio->StopSourceIfLive(entry.source, entry.generation);
        EraseBorrowedAudioHandleIfMatches(sourceHandle, entry);
    }

    bool NativeDiagnostics::AudioIsSourcePlayingForSound(const ::AudioEngine* audio, const void* sourceHandle,
                                                         std::string_view soundName, bool requireLooping)
    {
        BorrowedAudioHandleEntry entry{};
        if (!audio || !ValidBridgeString(soundName) || !LookupBorrowedAudioHandle(sourceHandle, entry) ||
            entry.engine != audio)
        {
            return false;
        }
        const ::AudioSource* live = audio->FindLiveSource(entry.source, entry.generation);
        if (!live)
        {
            EraseBorrowedAudioHandleIfMatches(sourceHandle, entry);
            return false;
        }
        return (!requireLooping || live->IsLooping) &&
               live->Sound == const_cast<::AudioEngine*>(audio)->GetSound(std::string(soundName));
    }

    void NativeDiagnostics::AudioSetSourceVolume(::AudioEngine* audio, void* sourceHandle, float requestedVolume)
    {
        BorrowedAudioHandleEntry entry{};
        if (!audio || !std::isfinite(requestedVolume) || requestedVolume < 0.0f ||
            !LookupBorrowedAudioHandle(sourceHandle, entry) || entry.engine != audio)
        {
            return;
        }
        if (!audio->SetSourceVolumeIfLive(entry.source, entry.generation, requestedVolume))
        {
            EraseBorrowedAudioHandleIfMatches(sourceHandle, entry);
        }
    }

    void NativeDiagnostics::AudioSetSourceEffectiveVolume(void* sourceHandle, float finalVolume)
    {
        if (!sourceHandle || !std::isfinite(finalVolume) || finalVolume < 0.0f)
        {
            return;
        }
        const auto token = std::bit_cast<uintptr_t>(sourceHandle);
        auto& reg = AudioHandles();
        std::lock_guard<std::mutex> lock(reg.mutex);
        const auto it = reg.entries.find(token);
        if (it == reg.entries.end())
        {
            return;
        }
        if (!it->second.engine || !reg.liveEngines.contains(it->second.engine) ||
            !it->second.engine->SetSourceVolumeIfLive(it->second.source, it->second.generation, finalVolume))
        {
            reg.entries.erase(it);
        }
    }

    bool NativeDiagnostics::AudioHasSound(const ::AudioEngine* audio, std::string_view name)
    {
        return audio && ValidBridgeString(name) && const_cast<::AudioEngine*>(audio)->GetSound(std::string(name));
    }

    float NativeDiagnostics::AudioGetMasterVolume(const ::AudioEngine* audio)
    {
        return audio ? audio->GetMasterVolume() : 0.0f;
    }

    float NativeDiagnostics::AudioGetSFXVolume(const ::AudioEngine* audio)
    {
        return audio ? audio->GetSFXVolume() : 0.0f;
    }

    std::string NativeDiagnostics::ResolveModuleProjectRootUtf8(std::string_view workingDirUtf8,
                                                                std::string_view executableDirUtf8)
    {
        if (workingDirUtf8.contains('\0') || executableDirUtf8.contains('\0'))
        {
            return {};
        }
        try
        {
            return ResolveModuleProjectRoot(BridgeUtf8Path(workingDirUtf8), BridgeUtf8Path(executableDirUtf8));
        }
        catch (const std::filesystem::filesystem_error&)
        {
            return {};
        }
    }

    bool NativeDiagnostics::ResolveConfinedProjectAssetPath(std::string_view projectRootUtf8,
                                                            std::string_view declaredPathUtf8,
                                                            std::string& outNativePathUtf8,
                                                            std::string& outVirtualPathUtf8)
    {
        outNativePathUtf8.clear();
        outVirtualPathUtf8.clear();
        if (!ValidBridgeString(projectRootUtf8) || !ValidBridgeString(declaredPathUtf8))
        {
            return false;
        }
        const auto resolved = ResolveProjectAssetPath(projectRootUtf8, declaredPathUtf8);
        if (!resolved)
        {
            return false;
        }
        const auto native = resolved->nativePath.u8string();
        outNativePathUtf8.assign(reinterpret_cast<const char*>(native.data()), native.size());
        const auto virtualPath = BridgeUtf8Path(declaredPathUtf8).lexically_normal().generic_u8string();
        outVirtualPathUtf8.assign(reinterpret_cast<const char*>(virtualPath.data()), virtualPath.size());
        return true;
    }

    void NativeDiagnostics::TimeOfDayGetSunState(IEngineContext* context, float& outHour, float outSunDir[3],
                                                 float outSunColor[3], float& outSunIntensity)
    {
        const auto* time = context ? context->GetTimeOfDay() : nullptr;
        outHour = time ? time->GetTimeOfDay() : 12.0f;
        outSunIntensity = time ? time->GetSunIntensity() : 1.0f;
        const auto direction = time ? time->GetSunDirection() : DirectX::XMFLOAT3{0.0f, 1.0f, 0.0f};
        const auto color = time ? time->GetSunColor() : DirectX::XMFLOAT3{1.0f, 1.0f, 1.0f};
        if (outSunDir)
        {
            outSunDir[0] = direction.x;
            outSunDir[1] = direction.y;
            outSunDir[2] = direction.z;
        }
        if (outSunColor)
        {
            outSunColor[0] = color.x;
            outSunColor[1] = color.y;
            outSunColor[2] = color.z;
        }
    }

    void NativeDiagnostics::TimeOfDaySetState(IEngineContext* context, float hour, float timeScale, bool paused)
    {
        auto* time = context ? context->GetTimeOfDay() : nullptr;
        if (time && std::isfinite(hour) && std::isfinite(timeScale) && timeScale >= 0.0f)
        {
            time->SetTimeOfDay(hour);
            time->SetTimeScale(timeScale);
            time->SetPaused(paused);
        }
    }

    void NativeDiagnostics::TimeOfDayTick(IEngineContext* context, float deltaTime)
    {
        auto* time = context ? context->GetTimeOfDay() : nullptr;
        if (time && std::isfinite(deltaTime) && deltaTime >= 0.0f)
        {
            time->Update(deltaTime);
        }
    }

    NativeWorldOriginSystem* NativeDiagnostics::WorldOriginCreate()
    {
        return new NativeWorldOriginSystem;
    }

    void NativeDiagnostics::WorldOriginDestroy(NativeWorldOriginSystem* handle)
    {
        delete handle;
    }

    void NativeDiagnostics::WorldOriginSetEnabled(NativeWorldOriginSystem* handle, bool enabled)
    {
        if (handle)
        {
            handle->system.SetEnabled(enabled);
        }
    }

    void NativeDiagnostics::WorldOriginSetThreshold(NativeWorldOriginSystem* handle, float threshold)
    {
        if (handle && std::isfinite(threshold) && threshold > 0.0f)
        {
            handle->system.SetRebasingThreshold(threshold);
        }
    }

    bool NativeDiagnostics::WorldOriginUpdate(NativeWorldOriginSystem* handle, ::World& world,
                                              const float referencePos[3])
    {
        if (!handle || !referencePos || !std::isfinite(referencePos[0]) || !std::isfinite(referencePos[1]) ||
            !std::isfinite(referencePos[2]))
        {
            return false;
        }
        const bool rebased =
            handle->system.Update(world.GetRegistry(), {referencePos[0], referencePos[1], referencePos[2]});
        handle->currentDistance = rebased ? 0.0f : std::hypot(referencePos[0], referencePos[1], referencePos[2]);
        return rebased;
    }

    NativeWorldOriginStats NativeDiagnostics::WorldOriginGetStats(const NativeWorldOriginSystem* handle)
    {
        NativeWorldOriginStats result;
        if (handle)
        {
            const auto& stats = handle->system.GetStats();
            const auto& offset = handle->system.GetAccumulatedOffset();
            result.totalRebases = stats.totalRebases;
            result.accumulatedOffset[0] = offset.x;
            result.accumulatedOffset[1] = offset.y;
            result.accumulatedOffset[2] = offset.z;
            result.currentDistanceFromOrigin = handle->currentDistance;
            result.maxDistanceObserved = stats.maxDistanceFromOrigin;
            result.rebasingThreshold = handle->system.GetRebasingThreshold();
            result.enabled = handle->system.IsEnabled();
        }
        return result;
    }
} // namespace Spark
