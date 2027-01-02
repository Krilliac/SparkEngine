/**
 * @file PlaySceneSync.h
 * @brief Synchronizes starter entities with the scene supplied by the editor.
 */
#pragma once

#include "Core/PlayScene.h"
#include "Engine/ECS/Components.h"
#include "SceneManager/ReflectedSceneValidation.h"
#include "Utils/LogMacros.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Spark::Templates
{
    /// Game-thread only, owned by the editor-bound template session. Keep the last
    /// authored image separate from the simulation. Comparing two authored images
    /// prevents an unrelated edit from resetting a moving player, HUD or AI.
    class PlaySceneSync
    {
      public:
        explicit PlaySceneSync(std::filesystem::path path) : m_path(std::move(path)) {}

        // Only a verified session-owned destruction may retire a binding. Other
        // missing or recycled handles must still fail Refresh's ownership check.
        void OnGameplayDestroyed(EntityID source) { m_entities.erase(source); }

        template <class Session> bool Refresh(Session& session)
        {
            const auto now = std::chrono::steady_clock::now();
            if (m_previous)
            {
                if (now < m_nextPoll)
                {
                    return false;
                }
                m_nextPoll = now + std::chrono::milliseconds(100);
            }

            const auto stamp = FileStamp();
            if (!stamp)
            {
                return Reject("snapshot unavailable");
            }
            if (stamp == m_lastStamp)
            {
                return false;
            }

            // An invalid publication (including a disappearing file) cannot affect
            // the live registry, its entity subscriptions, or the last good image.
            auto next = std::make_unique<::World>(::World::EntityEventCleanupMode::Suppressed);
            std::string reason;
            if (!ReflectedSceneDetail::ReadPlaySceneSnapshot(*next, m_path, reason))
            {
                return Reject(reason);
            }
            if (stamp != FileStamp())
            {
                return Reject("snapshot changed during read");
            }

            auto& registry = next->GetRegistry();
            const auto cameras = registry.view<::Transform, ::Camera>();
            if (cameras.begin() == cameras.end())
            {
                return Reject("snapshot has no camera with a transform");
            }
            for (auto camera : cameras)
            {
                const auto& lens = registry.get<::Camera>(camera);
                if (!(lens.fov > 0 && lens.fov < 180 && lens.nearPlane > 0 && lens.farPlane > lens.nearPlane))
                {
                    return Reject("invalid camera projection");
                }
            }

            // Live handles include the EnTT generation and the session's ownership
            // tag. Never patch a recycled ID after a world or module replacement.
            for (const auto& [source, live] : m_entities)
            {
                if (!session.Owns(static_cast<uint32_t>(live)))
                {
                    return Reject("the live scene is no longer owned by this session");
                }
                const auto* camera = m_previous->GetComponent<::Camera>(source);
                const auto* name = m_previous->GetComponent<::NameComponent>(source);
                if (camera && (camera->isMainCamera || (name && name->name == "Main Camera")) &&
                    !registry.all_of<::Camera, ::Transform>(source))
                {
                    return Reject("removing a bound gameplay camera requires restarting play");
                }
            }

            std::vector<ComponentEdit> edits;
            if (!PrepareEdits(*next, edits))
            {
                return Reject("unsupported component or field");
            }
            Apply(session, *next, edits);

            const char* event = m_previous ? "SPARK_PLAY_SCENE_UPDATED" : "SPARK_PLAY_SCENE_LOADED";
            m_previous = std::move(next);
            m_lastStamp = stamp;
            m_reportedFailure = false;
            SPARK_LOG_INFO(LogCategory::Game, "%s entities=%zu", event, m_entities.size());
            std::fprintf(stdout, "%s entities=%zu\n", event, m_entities.size());
            std::fflush(stdout);
            return true;
        }

      private:
        using Stamp = std::pair<std::filesystem::file_time_type, std::uintmax_t>;

        // An authored ID with no live binding is a tombstone. Its lifetime ends
        // when the editor removes that exact generation from the next snapshot.
        bool IsTombstone(EntityID id) const
        {
            return m_previous && !m_entities.contains(id) && m_previous->GetRegistry().valid(id);
        }

        std::optional<Stamp> FileStamp() const
        {
            std::error_code ec;
            const auto modified = std::filesystem::last_write_time(m_path, ec);
            if (ec)
            {
                return {};
            }
            const auto size = std::filesystem::file_size(m_path, ec);
            if (ec)
            {
                return {};
            }
            return Stamp{modified, size};
        }

        bool Reject(const std::string& reason)
        {
            if (!m_reportedFailure)
            {
                SPARK_LOG_WARN(LogCategory::Game, "[-playScene] Snapshot rejected: %s", reason.c_str());
            }
            m_reportedFailure = true;
            return false;
        }

        struct ComponentEdit
        {
            EntityID entity;
            const ComponentOps* operations;
            bool remove;
            std::vector<std::pair<const FieldInfo*, std::string>> fields;
        };

        // Build and validate the field delta before crossing the live-world boundary.
        // The scene serializer treats each position/rotation/scale vector as one field.
        bool PrepareEdits(::World& next, std::vector<ComponentEdit>& edits) const
        {
            auto& factory = ComponentFactory::Get();
            for (const auto& type : factory.GetRegisteredNames())
            {
                if (ReflectedSceneDetail::IsEntityLevel(type))
                {
                    continue;
                }
                const auto* ops = factory.GetOperations(type);
                const auto* info = TypeRegistry::Get().FindTypeByName(type);
                if (!ops || !ops->has)
                {
                    continue;
                }
                for (auto&& [entity] : next.GetRegistry().storage<entt::entity>().each())
                {
                    if (IsTombstone(entity))
                    {
                        continue;
                    }
                    const auto raw = static_cast<uint32_t>(entity);
                    const bool before = m_entities.contains(entity) && ops->has(m_previous.get(), raw);
                    const bool after = ops->has(&next, raw);
                    if (!before && !after)
                    {
                        continue;
                    }
                    if (!info || !ops->add || !ops->remove || !ops->getRaw)
                    {
                        return false;
                    }

                    ComponentEdit edit{entity, ops, !after, {}};
                    if (after)
                    {
                        void* source = ops->getRaw(&next, raw);
                        const void* previous = before ? ops->getRaw(m_previous.get(), raw) : nullptr;
                        if (!source || (before && !previous))
                        {
                            return false;
                        }
                        for (const auto& field : info->fields)
                        {
                            if (!ReflectedSceneDetail::IsRoundTrippableField(field))
                            {
                                continue;
                            }
                            auto value = GetFieldAsString(source, field);
                            if (previous && value == GetFieldAsString(previous, field))
                            {
                                continue;
                            }
                            if (!SetFieldFromString(source, field, value))
                            {
                                return false;
                            }
                            edit.fields.emplace_back(&field, std::move(value));
                        }
                    }
                    if (before != after || !edit.fields.empty())
                    {
                        edits.push_back(std::move(edit));
                    }
                }
            }
            return true;
        }

        static EntityID Parent(const ::World& world, EntityID entity)
        {
            const auto* transform = world.GetComponent<::Transform>(entity);
            return transform ? transform->parent : entt::null;
        }

        template <class Session> void Apply(Session& session, ::World& next, const std::vector<ComponentEdit>& edits)
        {
            auto& world = *session.GetWorld();
            auto& registry = world.GetRegistry();
            auto& source = next.GetRegistry();
            std::vector<std::pair<EntityID, EntityID>> links;
            for (auto&& [id] : source.storage<entt::entity>().each())
            {
                if (IsTombstone(id))
                {
                    continue;
                }
                const auto* name = source.try_get<::NameComponent>(id);
                const bool added = !m_entities.contains(id);
                if (added)
                {
                    const auto live = world.CreateEntity(name ? name->name : "");
                    session.TagOwnedEntity(world, live, id);
                    session.owned.insert(static_cast<uint32_t>(live));
                    m_entities.emplace(id, live);
                }
                const auto live = m_entities.at(id);
                if (!added)
                {
                    const auto* prior = m_previous->GetComponent<::NameComponent>(id);
                    if (name && (!prior || name->name != prior->name))
                    {
                        registry.template emplace_or_replace<::NameComponent>(live, *name);
                    }
                    else if (!name && prior)
                    {
                        registry.template remove<::NameComponent>(live);
                    }
                }

                // Detach changed edges first so reversing a parent/child pair cannot
                // create a transient cycle. New edges are joined after every ID exists.
                const auto parent = Parent(next, id);
                if (added || parent != Parent(*m_previous, id))
                {
                    if (!added && registry.template all_of<::Transform>(live))
                    {
                        world.SetParent(live, entt::null);
                    }
                    if (parent != entt::null && !IsTombstone(parent))
                    {
                        links.emplace_back(live, parent);
                    }
                }
            }

            for (const auto& edit : edits)
            {
                const auto live = m_entities.at(edit.entity);
                const auto raw = static_cast<uint32_t>(live);
                const auto& ops = *edit.operations;
                if (edit.remove)
                {
                    if (ops.has(&world, raw))
                    {
                        ops.remove(&world, raw);
                    }
                    continue;
                }
                if (!ops.has(&world, raw))
                {
                    ops.add(&world, raw);
                }
                auto* component = ops.getRaw(&world, raw);
                for (const auto& [field, value] : edit.fields)
                {
                    SetFieldFromString(component, *field, value);
                }
                if (auto* mesh = registry.template try_get<::MeshRenderer>(live))
                {
                    mesh->worldMatrixDirty = true;
                }
            }
            for (const auto& [child, parent] : links)
            {
                world.SetParent(child, m_entities.at(parent));
            }

            std::erase_if(m_entities,
                          [&](const auto& pair)
                          {
                              if (source.valid(pair.first))
                              {
                                  return false;
                              }
                              session.owned.erase(static_cast<uint32_t>(pair.second));
                              world.DestroyEntity(pair.second);
                              return true;
                          });
        }

        std::filesystem::path m_path;
        std::chrono::steady_clock::time_point m_nextPoll{};
        std::optional<Stamp> m_lastStamp;
        std::unique_ptr<::World> m_previous;
        std::unordered_map<EntityID, EntityID> m_entities;
        bool m_reportedFailure = false;
    };
} // namespace Spark::Templates
