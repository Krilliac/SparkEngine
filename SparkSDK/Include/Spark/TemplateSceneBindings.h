#pragma once

#include <Spark/ITemplateSceneService.h>
#include <vector>

namespace Spark
{
    /// Game-thread helper for small, named starter scenes. The module owns this cache for one
    /// borrowed scene session. Only binding a new entity grows storage. Poll and Write allocate
    /// nothing. Track the authored pose separately from the last successful simulation write
    /// so editing a jumping actor's scale cannot promote its current height to a new spawn.
    class TemplateSceneBindings
    {
      public:
        void Begin(ITemplateSceneService& scene, TemplateSceneSessionId session)
        {
            m_scene = &scene;
            m_session = session;
            m_entries.clear();
        }

        bool Read(TemplateEntityId id, TemplateTransform& pose)
        {
            if (const auto* entry = Find(id))
            {
                pose = entry->authored;
                return entry->present;
            }
            if (!m_scene || id == InvalidTemplateEntity || !m_scene->GetTransform(m_session, id, pose))
            {
                return false;
            }
            m_entries.push_back({id, pose, pose});
            return true;
        }

        bool Write(TemplateEntityId id, const TemplateTransform& pose)
        {
            if (!m_scene || !m_scene->SetTransform(m_session, id, pose))
            {
                return false;
            }
            if (auto* entry = Find(id))
            {
                entry->applied = pose;
            }
            return true;
        }

        /// Call before input and simulation. The scene service merges editor changes in
        /// reflected field groups, leaving the other fields at their current gameplay values.
        bool Poll()
        {
            if (!m_scene || !m_scene->IsSessionActive(m_session))
            {
                return false;
            }
            bool changed = false;
            for (auto& entry : m_entries)
            {
                TemplateTransform live{};
                entry.moved = entry.turned = false;
                const bool present = m_scene->GetTransform(m_session, entry.id, live);
                changed |= present != entry.present;
                entry.present = present;
                if (!present)
                {
                    continue;
                }

                const auto& prev = entry.applied;
                auto& base = entry.authored;
                if (live.posX != prev.posX || live.posY != prev.posY || live.posZ != prev.posZ)
                {
                    base.posX = live.posX;
                    base.posY = live.posY;
                    base.posZ = live.posZ;
                    entry.moved = true;
                    changed = true;
                }
                if (live.rotX != prev.rotX || live.rotY != prev.rotY || live.rotZ != prev.rotZ)
                {
                    base.rotX = live.rotX;
                    base.rotY = live.rotY;
                    base.rotZ = live.rotZ;
                    entry.turned = true;
                    changed = true;
                }
                if (live.scaleX != prev.scaleX || live.scaleY != prev.scaleY || live.scaleZ != prev.scaleZ)
                {
                    base.scaleX = live.scaleX;
                    base.scaleY = live.scaleY;
                    base.scaleZ = live.scaleZ;
                    changed = true;
                }
                entry.applied = live;
            }
            return changed;
        }

        bool Moved(TemplateEntityId id)
        {
            const auto* entry = Find(id);
            return entry && entry->moved;
        }

        bool Turned(TemplateEntityId id)
        {
            const auto* entry = Find(id);
            return entry && entry->turned;
        }

      private:
        struct Entry
        {
            TemplateEntityId id;
            TemplateTransform authored;
            TemplateTransform applied;
            bool present = true;
            bool moved = false;
            bool turned = false;
        };

        Entry* Find(TemplateEntityId id)
        {
            for (auto& entry : m_entries)
            {
                if (entry.id == id)
                {
                    return &entry;
                }
            }
            return nullptr;
        }

        ITemplateSceneService* m_scene = nullptr;
        TemplateSceneSessionId m_session = InvalidTemplateSceneSession;
        std::vector<Entry> m_entries;
    };
} // namespace Spark
