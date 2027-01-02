/**
 * @file UndoHistoryCheckpoints.h
 * @brief In-memory checkpoints for one edited scene. UI thread only.
 *
 * The panel borrows its document until EditorUI detaches it. Commands share
 * immutable snapshots, never a panel, registry, component or list entry.
 * As for EditorDocument's own commands, SwapWorld clears history before
 * retiring the document. Serialization and comparison run on demand only.
 */

#pragma once

#include "../CommandHistory.h"
#include "../Core/EditorDocument.h"
#include "SceneManager/ReflectedSceneSerializer.h"

#include <nlohmann_json.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace SparkEditor
{
    class UndoHistoryCheckpoints
    {
      public:
        struct Change
        {
            std::string entity;
            std::string field;
            std::string before; ///< Named checkpoint
            std::string after;  ///< Current document
        };

        /// Rebinding the same World after undo/redo preserves the list.
        bool SetDocument(EditorDocument* document)
        {
            const auto* world = document ? document->GetWorld() : nullptr;
            if (m_document == document && m_world == world)
            {
                return false;
            }
            m_document = document;
            m_world = world;
            m_entries.clear();
            ClearPreview();
            m_error.clear();
            return true;
        }

        bool Bound() const { return m_document && m_world && m_document->GetWorld() == m_world; }
        size_t Count() const { return Bound() ? m_entries.size() : 0; }
        const std::string& Name(size_t index) const { return m_entries.at(index).name; }
        const std::string& Error() const { return m_error; }
        const std::vector<Change>& Changes() const { return m_changes; }
        size_t ChangeCount() const { return m_changeCount; }

        bool HasPreview(size_t index) const
        {
            return index < Count() && m_preview && index == m_previewIndex &&
                   m_previewSequence == UndoRedoManager::GetInstance().GetEditSequence();
        }

        /// Capture without modifying history, saved state or the redo branch.
        bool Capture(std::string name)
        {
            if (!Ready())
            {
                return false;
            }
            const auto first = name.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
            {
                return Fail("Enter a checkpoint name.");
            }
            name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
            if (name.find("##") != std::string::npos || name.find_first_of("\r\n") != std::string::npos)
            {
                return Fail("Use a single line without ## in the name.");
            }
            size_t remaining = Spark::kMaxSceneDocumentBytes;
            for (const auto& entry : m_entries)
            {
                if (entry.name == name)
                {
                    return Fail("A checkpoint with that name already exists.");
                }
                remaining -= entry.snapshot->scene.size();
            }
            auto snapshot = ReadDocument();
            if (!snapshot)
            {
                return false;
            }
            if (m_entries.size() >= 16 || snapshot->scene.size() > remaining)
            {
                return Fail("Checkpoint storage is full. Remove an older checkpoint first.");
            }
            m_entries.push_back({std::move(name), std::move(snapshot)});
            ClearPreview();
            m_preview = m_entries.back().snapshot;
            m_previewIndex = Count() - 1;
            m_previewSequence = UndoRedoManager::GetInstance().GetEditSequence();
            return true;
        }

        bool Remove(size_t index)
        {
            if (!Ready() || index >= Count())
            {
                return false;
            }
            m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
            ClearPreview();
            return true;
        }

        /// Build a bounded presentation of the delta, retaining the exact
        /// compared scene so a later confirmation cannot silently replace new edits.
        bool Compare(size_t index)
        {
            ClearPreview();
            if (!Ready() || index >= Count())
            {
                return false;
            }
            auto live = ReadDocument();
            if (!live)
            {
                return false;
            }
            const auto& before = m_entries[index].snapshot->scene;
            if (live->scene != before)
            {
                try
                {
                    Diff(Index(before), Index(live->scene));
                }
                catch (const std::exception& ex)
                {
                    ClearPreview();
                    return Fail(std::string("Cannot compare this scene. ") + ex.what());
                }
            }
            m_preview = std::move(live);
            m_previewIndex = index;
            m_previewSequence = UndoRedoManager::GetInstance().GetEditSequence();
            return true;
        }

        /// Restore as one CommandHistory step. The panel requires a fresh
        /// preview, including a byte check for edits outside command dispatch.
        bool Restore(size_t index, bool requirePreview = false)
        {
            if (!Ready() || index >= Count())
            {
                return false;
            }
            if (UndoRedoManager::GetInstance().GetMaxStackDepth() == 0)
            {
                return Fail("Enable undo history before restoring a checkpoint.");
            }
            auto live = ReadDocument();
            if (!live)
            {
                return false;
            }
            if (requirePreview && (!HasPreview(index) || m_preview->scene != live->scene))
            {
                ClearPreview();
                return Fail("The scene changed. Compare it again before restoring.");
            }
            const auto& target = m_entries[index];
            if (target.snapshot->scene == live->scene)
            {
                return Fail("The scene already matches this checkpoint.");
            }

            auto replay = [document = m_document, world = m_world](std::shared_ptr<const Snapshot> snapshot)
            {
                return [document, world, snapshot = std::move(snapshot)]()
                {
                    if (document->GetWorld() != world || !document->Restore(snapshot->scene, entt::null))
                    {
                        throw std::runtime_error("The checkpoint could not be restored in this document.");
                    }
                    document->SetSelectedEntities(snapshot->selection);
                };
            };
            try
            {
                Spark::Editor::CommandHistory::GetInstance().Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                    replay(target.snapshot), replay(std::move(live)), "Restore checkpoint " + target.name));
            }
            catch (const std::exception& ex)
            {
                ClearPreview();
                return Fail(ex.what());
            }
            ClearPreview();
            return true;
        }

      private:
        struct Snapshot
        {
            std::string scene;
            std::vector<::EntityID> selection;
        };
        struct Entry
        {
            std::string name;
            std::shared_ptr<const Snapshot> snapshot;
        };

        bool Fail(std::string message)
        {
            m_error = std::move(message);
            return false;
        }

        bool Ready()
        {
            m_error.clear();
            if (!Bound())
            {
                return Fail("Open a scene first.");
            }
            const auto& manager = UndoRedoManager::GetInstance();
            if (manager.IsTransientSessionActive() || manager.IsTransactionActive() || manager.IsDispatchingCommand())
            {
                return Fail("Finish the current play session or edit first.");
            }
            return true;
        }

        std::shared_ptr<const Snapshot> ReadDocument()
        {
            auto snapshot = std::make_shared<Snapshot>();
            // Same reflected format as EditorDocument::Capture, with the writer's
            // finite-value checks. Reject a lossy undo image before touching history.
            if (!Spark::TrySerializeWorld(*m_world, snapshot->scene, &m_error))
            {
                return {};
            }
            snapshot->selection = m_document->GetSelectedEntities();
            return snapshot;
        }

        void ClearPreview()
        {
            m_changes.clear();
            m_changeCount = 0;
            m_preview.reset();
        }

        using Fields = std::map<std::string, std::string>;
        using Scene = std::map<uint64_t, Fields>;

        // Full versioned IDs distinguish duplicate names and recycled slots.
        // Child order is encoded by scene array order, even when parents match.
        static Scene Index(const std::string& text)
        {
            const auto root = nlohmann::json::parse(text, Spark::kMaxSceneDocumentValues);
            Scene scene;
            std::map<int64_t, size_t> siblings;
            for (const auto& entity : root.at("entities"))
            {
                auto& fields = scene[entity.at("id").get<uint64_t>()];
                fields["Name"] = entity.at("name").get<std::string>();
                const auto parent = entity.at("parent").get<int64_t>();
                fields["Parent"] = parent < 0 ? "Root" : "#" + std::to_string(parent);
                if (parent >= 0)
                {
                    fields["Sibling order"] = std::to_string(++siblings[parent]);
                }
                for (const auto& component : entity.at("components"))
                {
                    const auto type = component.at("type").get<std::string>();
                    fields[type] = "Present";
                    for (const auto& field : component.at("fields").items())
                    {
                        fields[type + "." + field.key] = field.value.get<std::string>();
                    }
                }
            }
            return scene;
        }

        void Diff(const Scene& before, const Scene& after)
        {
            auto add = [&](uint64_t id, const Fields& fields, const std::string& key, const std::string& oldValue,
                           const std::string& newValue)
            {
                if (++m_changeCount <= 256)
                {
                    const auto& name = fields.at("Name");
                    m_changes.push_back(
                        {(name.empty() ? "Unnamed" : name) + " #" + std::to_string(id), key, oldValue, newValue});
                }
            };
            for (const auto& [id, oldFields] : before)
            {
                const auto found = after.find(id);
                if (found == after.end())
                {
                    add(id, oldFields, "Entity", "Present", "Removed");
                    continue;
                }
                const auto& fields = found->second;
                for (const auto& [key, oldValue] : oldFields)
                {
                    const auto value = fields.find(key);
                    if (value == fields.end())
                    {
                        add(id, oldFields, key, oldValue, "(absent)");
                    }
                    else if (oldValue != value->second)
                    {
                        add(id, oldFields, key, oldValue, value->second);
                    }
                }
                for (const auto& [key, value] : fields)
                {
                    if (!oldFields.contains(key))
                    {
                        add(id, fields, key, "(absent)", value);
                    }
                }
            }
            for (const auto& [id, fields] : after)
            {
                if (!before.contains(id))
                {
                    add(id, fields, "Entity", "(absent)", "Added");
                }
            }
        }

        EditorDocument* m_document = nullptr;
        const ::World* m_world = nullptr;
        std::vector<Entry> m_entries;
        std::string m_error;
        std::shared_ptr<const Snapshot> m_preview;
        size_t m_previewIndex = 0;
        uint64_t m_previewSequence = 0;
        std::vector<Change> m_changes;
        size_t m_changeCount = 0;
    };
} // namespace SparkEditor
