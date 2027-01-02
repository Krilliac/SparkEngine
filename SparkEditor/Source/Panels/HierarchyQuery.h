/// @file HierarchyQuery.h
/// Shared World-backed hierarchy and inspector semantics. No renderer or ImGui context is needed.
#pragma once

#include "Engine/ECS/Components.h"
#include "SparkUI/TextFilter.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SparkEditor::Outliner
{
    enum class Scope : std::uint8_t
    {
        All,
        Mesh,
        Light,
        Camera,
        Sprite,
        Audio,
        Spawn,
        Entity,
        Hidden
    };

    inline const char* Title(Scope scope)
    {
        switch (scope)
        {
        case Scope::Mesh:
            return "Mesh";
        case Scope::Light:
            return "Light";
        case Scope::Camera:
            return "Camera";
        case Scope::Sprite:
            return "Sprite";
        case Scope::Audio:
            return "Audio";
        case Scope::Spawn:
            return "Spawn";
        case Scope::Entity:
            return "Entity";
        case Scope::Hidden:
            return "Hidden";
        case Scope::All:
            return "All";
        }
        return "All";
    }

    /// Keep the badge, Inspector tile, type filter and text search in agreement on mixed entities.
    inline Scope Kind(const ::World& world, ::EntityID id)
    {
        const auto& registry = world.GetRegistry();
        if (registry.all_of<::Camera>(id))
        {
            return Scope::Camera;
        }
        if (registry.all_of<::LightComponent>(id))
        {
            return Scope::Light;
        }
        if (registry.all_of<::SpawnPointComponent>(id))
        {
            return Scope::Spawn;
        }
        if (registry.all_of<::AudioSourceComponent>(id))
        {
            return Scope::Audio;
        }
        if (registry.all_of<::SpriteRenderer>(id))
        {
            return Scope::Sprite;
        }
        if (registry.all_of<::MeshRenderer>(id))
        {
            return Scope::Mesh;
        }
        return Scope::Entity;
    }

    inline std::string_view Name(const ::World& world, ::EntityID id)
    {
        const auto* name = world.GetRegistry().try_get<::NameComponent>(id);
        return name && !name->name.empty() ? std::string_view(name->name) : "Entity";
    }

    inline std::string Label(const ::World& world, ::EntityID id)
    {
        std::string label(Name(world, id));
        std::replace_if(label.begin(), label.end(), [](unsigned char c) { return c < ' '; }, ' ');
        return label;
    }

    inline ::EntityID Parent(const ::World& world, ::EntityID id)
    {
        const auto& registry = world.GetRegistry();
        const auto* transform = registry.try_get<::Transform>(id);
        if (transform && transform->parent != id && registry.valid(transform->parent))
        {
            return transform->parent;
        }
        return entt::null;
    }

    struct Eye
    {
        bool available = false;
        bool visible = true;
    };

    inline Eye Visibility(const ::World& world, ::EntityID id)
    {
        const auto& registry = world.GetRegistry();
        const auto* mesh = registry.try_get<::MeshRenderer>(id);
        const auto* sprite = registry.try_get<::SpriteRenderer>(id);
        const auto* active = registry.try_get<::ActiveComponent>(id);
        return {mesh || sprite || active,
                (!mesh || mesh->visible) && (!sprite || sprite->visible) && (!active || active->active)};
    }

    /// Both panels call this only AFTER their live component walk. Recording a snapshot can synchronously
    /// replace the registry even though its owning World keeps the same address.
    template <typename Owner> bool ToggleVisibility(Owner* owner, ::World* world, ::EntityID id)
    {
        if (!owner || !world || owner->GetWorld() != world || !world->GetRegistry().valid(id))
        {
            return false;
        }
        const Eye eye = Visibility(*world, id);
        if (!eye.available)
        {
            return false;
        }
        const std::string before = owner->CaptureDocumentSnapshot();
        if (before.empty())
        {
            return false;
        }

        auto& registry = world->GetRegistry();
        auto* mesh = registry.try_get<::MeshRenderer>(id);
        auto* sprite = registry.try_get<::SpriteRenderer>(id);
        auto* active = registry.try_get<::ActiveComponent>(id);
        const bool meshWasVisible = mesh && mesh->visible;
        const bool spriteWasVisible = sprite && sprite->visible;
        const bool wasActive = active && active->active;
        // Hide both renderers on a mixed entity without pausing its logic. Reveal clears all blockers.
        if (mesh)
        {
            mesh->visible = !eye.visible;
        }
        if (sprite)
        {
            sprite->visible = !eye.visible;
        }
        if (active && (!eye.visible || (!mesh && !sprite)))
        {
            active->active = !eye.visible;
        }
        if (owner->RecordAppliedDocumentMutation(before, "Toggle Entity Visibility"))
        {
            return true;
        }

        // A rejected history entry must not leave an unrecorded change.
        if (owner->GetWorld() == world && registry.valid(id))
        {
            if (auto* restored = registry.try_get<::MeshRenderer>(id))
            {
                restored->visible = meshWasVisible;
            }
            if (auto* restored = registry.try_get<::SpriteRenderer>(id))
            {
                restored->visible = spriteWasVisible;
            }
            if (auto* restored = registry.try_get<::ActiveComponent>(id))
            {
                restored->active = wasActive;
            }
        }
        return false;
    }

    template <typename Document> bool Select(Document* document, ::World* world, ::EntityID expected, ::EntityID target)
    {
        if (!document || !world || document->GetWorld() != world || document->GetSelectedEntity() != expected ||
            !world->GetRegistry().valid(target))
        {
            return false;
        }
        if (expected != target)
        {
            document->SetSelectedEntity(target);
        }
        return true;
    }

    /// The hierarchy's payload is a uint32_t. Its live source belongs to this panel's current
    /// registry and is discarded on every rebind, even where two documents reuse the same ID.
    inline ::EntityID ResolveDrop(const ::World& world, ::EntityID source, const void* bytes, int size)
    {
        if (!bytes || size != static_cast<int>(sizeof(uint32_t)) || !world.GetRegistry().valid(source))
        {
            return entt::null;
        }
        uint32_t raw = 0;
        std::memcpy(&raw, bytes, sizeof(raw));
        if (static_cast<::EntityID>(raw) != source)
        {
            return entt::null;
        }
        return source;
    }

    struct Filter
    {
        Scope scope = Scope::All;
        std::string_view text;
        static constexpr std::string_view spaces = " \n\r\t";

        [[nodiscard]] bool Active() const { return scope != Scope::All || text.find_first_not_of(spaces) != text.npos; }

        /// Whitespace joins terms with AND. A term may match the name, badge or exact decimal entity ID.
        [[nodiscard]] bool Matches(const ::World& world, ::EntityID id) const
        {
            if (!world.GetRegistry().valid(id))
            {
                return false;
            }
            if (!Active())
            {
                return true;
            }
            const auto kind = Kind(world, id);
            if (scope == Scope::Hidden ? Visibility(world, id).visible : scope != Scope::All && scope != kind)
            {
                return false;
            }
            const auto name = Name(world, id);
            for (std::size_t pos = text.find_first_not_of(spaces); pos != text.npos;
                 pos = text.find_first_not_of(spaces, pos))
            {
                const auto end = text.find_first_of(spaces, pos);
                const auto term = text.substr(pos, end - pos);
                if (term.size() > 1 && term.front() == '#' && term.find_first_not_of("0123456789", 1) == term.npos)
                {
                    uint32_t number = 0;
                    const auto parsed = std::from_chars(term.data() + 1, term.data() + term.size(), number);
                    if (parsed.ec != std::errc{} || number != static_cast<uint32_t>(id))
                    {
                        return false;
                    }
                }
                else if (!Spark::Ui::ContainsIgnoreCase(name, term) &&
                         !Spark::Ui::ContainsIgnoreCase(Title(kind), term))
                {
                    return false;
                }
                if (end == text.npos)
                {
                    break;
                }
                pos = end;
            }
            return true;
        }
    };

    /// A single frame's hierarchy. Ancestors provide context but never count as results or receive Enter.
    struct View
    {
        std::vector<::EntityID> roots;
        std::size_t total = 0;
        bool filtered = false;
        std::vector<::EntityID> hits;
        std::unordered_map<::EntityID, bool> paths;
        std::unordered_set<::EntityID> expand;
        ::EntityID focus = entt::null;
        ::EntityID toggle = entt::null;
        bool renameDrawn = false;

        View(::World& world, const Filter& filter) : filtered(filter.Active())
        {
            for (auto&& [id] : world.GetRegistry().storage<entt::entity>().each())
            {
                ++total;
                if (Parent(world, id) == entt::null)
                {
                    roots.push_back(id);
                }
            }
            if (!filtered)
            {
                return;
            }

            // Match tree order, including authored sibling order, rather than allocation order.
            std::vector<::EntityID> stack(roots.rbegin(), roots.rend());
            while (!stack.empty())
            {
                const auto id = stack.back();
                stack.pop_back();
                if (filter.Matches(world, id))
                {
                    hits.push_back(id);
                    paths[id] = true;
                    auto parent = Parent(world, id);
                    while (parent != entt::null && paths.emplace(parent, false).second)
                    {
                        parent = Parent(world, parent);
                    }
                }
                if (const auto* t = world.GetRegistry().try_get<::Transform>(id))
                {
                    for (const auto child : std::views::reverse(t->children))
                    {
                        if (world.GetRegistry().valid(child) && Parent(world, child) == id)
                        {
                            stack.push_back(child);
                        }
                    }
                }
            }
        }

        [[nodiscard]] bool Contains(::EntityID id) const { return !filtered || paths.contains(id); }
        [[nodiscard]] bool Context(::EntityID id) const
        {
            const auto it = paths.find(id);
            return it != paths.end() && !it->second;
        }

        /// direction zero confirms the current match, or selects the first hit when none is active.
        [[nodiscard]] ::EntityID Navigate(::EntityID current, int direction) const
        {
            if (hits.empty())
            {
                return entt::null;
            }
            const auto it = std::find(hits.begin(), hits.end(), current);
            if (it == hits.end())
            {
                return direction < 0 ? hits.back() : hits.front();
            }
            if (direction < 0)
            {
                return it == hits.begin() ? hits.back() : *(it - 1);
            }
            if (direction > 0)
            {
                return it + 1 == hits.end() ? hits.front() : *(it + 1);
            }
            return *it;
        }

        void Reveal(const ::World& world, ::EntityID target)
        {
            if (!world.GetRegistry().valid(target) || !Contains(target))
            {
                return;
            }
            focus = target;
            auto parent = Parent(world, target);
            while (parent != entt::null && expand.insert(parent).second)
            {
                parent = Parent(world, parent);
            }
        }
    };
} // namespace SparkEditor::Outliner
