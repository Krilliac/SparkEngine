/**
 * @file EngineSdkServices.cpp
 * @brief Resolve public module services from this context's current registry.
 */
#include "EngineContext.h"
#include "Audio/MusicManager.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Game/TemplateRuntime.h"

#include <algorithm>
#include <cmath>
#include <string>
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
            return false;
        const auto relative = resolved.lexically_relative(root);
        return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
    }

    struct TemplateSession
    {
        explicit TemplateSession(std::string_view module) : name(module) {}

        std::string name;
        std::string projectRootUtf8;
        Templates::TemplateRuntimeScene scene;
        // The legacy bridge validates generations but accepts any live world ID.
        // Keep a session-local membership index for the public handle boundary.
        std::unordered_set<TemplateEntityId> owned;

        template <class T> const T* Get(TemplateEntityId id) const
        {
            return owned.contains(id) ? scene.Get<T>(id) : nullptr;
        }

        bool Load(EngineContext& context, const char* const* paths, size_t count)
        {
            auto* world = context.GetWorld();
            if (!world || !paths || !count || scene.IsActive())
                return false;

            std::error_code ec;
            const auto root = fs::current_path(ec);
            if (ec)
                return false;
            const auto canonicalRoot = fs::canonical(root, ec);
            if (ec)
                return false;

            // Append runs synchronously on the game thread. Compare complete versioned
            // IDs, including unnamed entities and recycled slots, never names or indices.
            auto& entities = world->GetRegistry().storage<entt::entity>();
            std::unordered_set<TemplateEntityId> existing;
            for (auto&& [id] : entities.each())
                existing.insert(static_cast<TemplateEntityId>(id));

            const auto accept = [&](const Templates::TemplateRuntimeScene& staged)
            {
                bool hasCamera = false;
                for (auto&& [id] : entities.each())
                {
                    const auto raw = static_cast<TemplateEntityId>(id);
                    if (existing.contains(raw))
                        continue;
                    owned.insert(raw);
                    if (staged.Get<::Camera>(raw) && staged.Get<::Transform>(raw))
                        hasCamera = true;
                }
                if (!hasCamera)
                    owned.clear();
                return hasCamera;
            };

            for (size_t i = 0; i < count; ++i)
            {
                if (!paths[i] || !*paths[i])
                    continue;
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
                    continue;

                const auto candidate = root / relative;
                auto backup = candidate;
                backup += ".bak";
                if (!fs::is_regular_file(candidate, ec) || !IsProjectFile(canonicalRoot, candidate) ||
                    !IsProjectFile(canonicalRoot, backup))
                    continue;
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

} // namespace

class EngineContext::TemplateSceneService final : public SceneAdapter
{
  public:
    explicit TemplateSceneService(EngineContext& context) : m_context(context) {}

    void DetachWorld() override
    {
        std::erase_if(m_sessions, [](const auto& entry) { return entry.second.scene.IsActive(); });
    }

    TemplateSceneSessionId OpenSession(std::string_view moduleName) override
    {
        if (moduleName.empty() || moduleName.find_first_of("\r\n") != std::string_view::npos)
            return InvalidTemplateSceneSession;
        while (!m_next || m_sessions.contains(m_next))
            ++m_next;
        const auto id = m_next++;
        m_sessions.try_emplace(id, moduleName);
        return id;
    }

    bool LoadSceneFromCandidates(TemplateSceneSessionId session, const char* const* paths, size_t count) override
    {
        const auto it = m_sessions.find(session);
        return it != m_sessions.end() && it->second.Load(m_context, paths, count);
    }

    // TemplateRuntimeScene's destructor releases its mesh cache and only its own entities.
    void CloseSession(TemplateSceneSessionId session) override { m_sessions.erase(session); }
    bool IsSessionActive(TemplateSceneSessionId session) const override { return Active(session) != nullptr; }

    size_t GetOwnedEntityCount(TemplateSceneSessionId session) const override
    {
        const auto* active = Active(session);
        if (!active)
            return 0;
        const auto& registry = active->scene.GetWorld()->GetRegistry();
        return static_cast<size_t>(std::ranges::count_if(active->owned, [&](TemplateEntityId id)
                                                         { return registry.valid(static_cast<EntityID>(id)); }));
    }

    TemplateEntityId FindEntity(TemplateSceneSessionId session, std::string_view name) const override
    {
        const auto* active = Active(session);
        return active ? active->scene.Find(name) : InvalidTemplateEntity;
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
            return false;
        out = {t->position.x, t->position.y, t->position.z, t->rotation.x, t->rotation.y,
               t->rotation.z, t->scale.x,    t->scale.y,    t->scale.z};
        return true;
    }

    bool SetTransform(TemplateSceneSessionId session, TemplateEntityId id, const TemplateTransform& t) override
    {
        auto* active = Active(session);
        return active && active->owned.contains(id) &&
               active->scene.SetTransform(id, {t.posX, t.posY, t.posZ}, {t.rotX, t.rotY, t.rotZ},
                                          {t.scaleX, t.scaleY, t.scaleZ});
    }

    TemplateEntityId CreateHudSprite(TemplateSceneSessionId session, std::string_view name, std::string_view texture,
                                     const TemplateSpriteUvRect& uv, const TemplateColorRgba& tint) override
    {
        auto* active = Active(session);
        if (!active)
            return InvalidTemplateEntity;
        const auto id = active->scene.CreateSprite(name, std::string(texture), {uv.u0, uv.v0, uv.u1, uv.v1},
                                                   {tint.r, tint.g, tint.b, tint.a});
        if (id != InvalidTemplateEntity)
            active->owned.insert(id);
        return id;
    }

    bool PlaceHudSprite(TemplateSceneSessionId session, TemplateEntityId camera, TemplateEntityId sprite, float right,
                        float up, float distance, float width, float height) override
    {
        auto* active = Active(session);
        if (!active || !active->Get<::Camera>(camera) || !active->Get<::Transform>(camera) ||
            !active->Get<::SpriteRenderer>(sprite) || !active->Get<::Transform>(sprite))
            return false;
        active->scene.PlaceHud(camera, sprite, right, up, distance, width, height);
        return true;
    }

    void ResizeViewport(TemplateSceneSessionId session, int width, int height) override
    {
        if (auto* active = Active(session))
            active->scene.Resize(width, height);
    }

    void RenderSession(TemplateSceneSessionId session, TemplateEntityId camera) override
    {
        auto* active = Active(session);
        if (active && active->Get<::Camera>(camera) && active->Get<::Transform>(camera) &&
            active->scene.GetGraphics() == m_context.GetGraphics())
            active->scene.Render(camera);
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
        const auto* active = Active(session);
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

  private:
    TemplateSession* Active(TemplateSceneSessionId id) const
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end() || !it->second.scene.IsActive() ||
            it->second.scene.GetWorld() != m_context.GetWorld())
            return nullptr;
        return &it->second;
    }

    template <class T> const T* Get(TemplateSceneSessionId session, TemplateEntityId id) const
    {
        const auto* active = Active(session);
        return active ? active->Get<T>(id) : nullptr;
    }

    template <class T> T* GetMutable(TemplateSceneSessionId session, TemplateEntityId id)
    {
        auto* active = Active(session);
        return active && active->owned.contains(id) ? active->scene.Get<T>(id) : nullptr;
    }

    EngineContext& m_context;
    TemplateSceneSessionId m_next = 1;
    mutable std::unordered_map<TemplateSceneSessionId, TemplateSession> m_sessions;
};

Spark::ITemplateSceneService* EngineContext::GetTemplateSceneService()
{
    if (!m_templateSceneService)
        m_templateSceneService = std::make_unique<TemplateSceneService>(*this);
    return m_templateSceneService.get();
}
