/**
 * @file PlayScriptBindings.h
 * @brief Game-thread script ownership for a single editor play session.
 */
#pragma once

#include "Engine/Scripting/AngelScriptEngine.h"
#include "Game/PlayScriptWatch.h"
#include "Utils/FileUtils.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace Spark::Templates
{
    /// Only the play service owns these bindings. Never retain ECS pointers over VM calls.
    /// Check existing attachments each frame. File access and discovery of new components
    /// are limited to editor polling intervals, with storage proportional to declared scripts.
    class PlayScriptBindings
    {
        using Clock = PlayScriptWatch::Clock;
        using Path = std::filesystem::path;

        struct Binding
        {
            Script request;
            std::string module, source, error;
            uint64_t generation = 0;
            bool attempted = false;
        };

        struct FailedBuild
        {
            std::filesystem::file_time_type stamp;
            std::uintmax_t size;
            std::string error;
        };

      public:
        bool ReadyForExport() const
        {
            if (!m_trusted || !m_vm)
            {
                return false;
            }
            for (const auto& [id, entry] : m_bindings)
            {
                if (!entry.generation || m_vm->GetScriptGeneration(id) != entry.generation ||
                    !m_vm->IsScriptStarted(id) || m_vm->IsScriptFaulted(id) || !entry.error.empty())
                {
                    return false;
                }
            }
            return true;
        }

        /// Call before closing the owning session or detaching its world.
        void Reset(AngelScriptEngine* vm)
        {
            if (vm && vm == m_vm)
            {
                for (const auto& [id, entry] : m_bindings)
                {
                    Detach(id, entry);
                }
            }
            *this = {};
        }

        /// The predicate must verify both the session's owner tag and an authored source ID.
        template <class Session, class Authored>
        void Poll(AngelScriptEngine* vm, const Path& root, const Path& scene, Session& owner, Authored authored,
                  PlayScriptWatch& watch, Clock::time_point now = Clock::now(), bool standalone = false)
        {
            if (vm != m_vm)
            {
                Reset(vm);
                m_vm = vm;
            }
            auto& registry = owner.GetWorld()->GetRegistry();
            const auto desired = [&](EntityID id) -> const Script*
            {
                if (!registry.valid(id) || !authored(owner, id))
                {
                    return nullptr;
                }
                const auto* active = registry.template try_get<ActiveComponent>(id);
                const auto* script = registry.template try_get<Script>(id);
                return script && script->enabled && (!active || active->active) ? script : nullptr;
            };

            // Retire removed or changed declarations before the next gameplay tick, even
            // between file polls. A replacement made by gameplay owns its own generation.
            const auto removed =
                std::erase_if(m_bindings,
                              [&](const auto& pair)
                              {
                                  const auto& [id, entry] = pair;
                                  if (Matches(desired(id), entry.request) &&
                                      (!entry.generation || vm->GetScriptGeneration(id) == entry.generation))
                                  {
                                      return false;
                                  }
                                  Detach(id, entry);
                                  return true;
                              });
            if (!removed && now < m_next)
            {
                return;
            }

            constexpr auto interval = std::chrono::milliseconds(175);
            const auto dir = scene.parent_path();
            const auto trust = dir / "Scripts.trusted";
            std::error_code ec;
            if (!standalone && (!std::filesystem::is_regular_file(trust, ec) ||
                                SaveFileDurability::PathContainsLinkOrReparseEscape(trust)))
            {
                if (m_trusted)
                {
                    Reset(vm);
                    m_vm = vm;
                    watch = {};
                    Publish(dir, "0 0\nScript execution disabled");
                }
                m_next = now + interval;
                return;
            }
            m_trusted = true;
            m_next = now + interval;
            if (!vm)
            {
                if (!standalone)
                {
                    Publish(dir, "0 1\nScript runtime unavailable");
                }
                return;
            }

            // Global initializers and constructors may mutate the registry.
            m_pending.clear();
            for (const auto id : registry.template view<Script>())
            {
                const auto it = m_bindings.find(id);
                if ((it == m_bindings.end() || !it->second.attempted) && desired(id))
                {
                    m_pending.push_back(id);
                }
            }
            for (const auto id : m_pending)
            {
                const auto* script = desired(id);
                if (!script)
                {
                    continue;
                }
                auto& entry = m_bindings[id];
                entry.request = *script;
                entry.error = Prepare(root, id, entry);
                if (!entry.error.empty() || !Matches(desired(id), entry.request))
                {
                    continue;
                }
                if (vm->GetScriptGeneration(id))
                {
                    entry.error = "An existing script owns this entity";
                    continue;
                }
                entry.attempted = true;
                if (!vm->AttachScript(id, entry.request.className, entry.module))
                {
                    entry.error = vm->GetLastError();
                }
                else
                {
                    entry.generation = vm->GetScriptGeneration(id);
                    if (!Matches(desired(id), entry.request))
                    {
                        Detach(id, entry);
                        m_bindings.erase(id);
                    }
                }
            }
            if (!standalone)
            {
                watch.Poll(this, root, scene, now);
                Report(dir);
            }
        }

      private:
        static bool Matches(const Script* current, const Script& requested)
        {
            return current && current->scriptPath == requested.scriptPath &&
                   current->className == requested.className && current->moduleName == requested.moduleName;
        }

        void Detach(EntityID id, const Binding& entry)
        {
            if (entry.generation && m_vm->GetScriptGeneration(id) == entry.generation)
            {
                m_vm->DetachScript(id);
            }
        }

        std::string Prepare(const Path& root, EntityID id, Binding& entry)
        {
            namespace fs = std::filesystem;
            if (m_vm->GetScriptGeneration(id))
            {
                return "An existing script owns this entity";
            }

            auto relative = entry.request.scriptPath;
            std::replace(relative.begin(), relative.end(), '\\', '/');
            constexpr std::string_view prefix = "Assets/Scripts/";
            if (!relative.starts_with(prefix) || !relative.ends_with(".as") || relative.size() <= prefix.size() + 3 ||
                relative.find_first_of("/:$<>\"|?*", prefix.size()) != std::string::npos ||
                !FileUtils::IsValidUtf8(relative))
            {
                return "Expected Assets/Scripts/<file>.as";
            }
            entry.module = relative.substr(prefix.size(), relative.size() - prefix.size() - 3);
            if (!entry.request.moduleName.empty() && entry.request.moduleName != entry.module)
            {
                return "Module name must match the script filename stem";
            }
            if (entry.request.className.empty() || entry.request.className.find('\0') != std::string::npos)
            {
                return "Missing or invalid script class name";
            }

            // Match CompileScriptFile's stored spelling even with mixed Windows separators.
            const auto path = (root / FileUtils::PathFromUtf8(relative)).lexically_normal();
            std::error_code ec;
            if (SaveFileDurability::HasUnsafePathComponents(path, true) ||
                SaveFileDurability::PathContainsLinkOrReparseEscape(path) || !fs::is_regular_file(path, ec) ||
                fs::hard_link_count(path, ec) != 1 || fs::canonical(path, ec) != path || ec)
            {
                return "Script is missing or unsafe";
            }
            // The builder opens a narrow filename, while the VM decodes UTF-8 for its
            // include root. Both must identify exactly the file that was checked.
            const auto source = FileUtils::TryPathToNarrow(path);
            if (!source || FileUtils::PathFromUtf8(*source) != path)
            {
                return "Script path is not representable by the file compiler";
            }
            entry.source = *source;
            if (m_vm->HasCompiledModuleForPlay(entry.module))
            {
                if (m_vm->GetModuleFilePath(entry.module) != entry.source)
                {
                    return "A different source owns this module name";
                }
                return {};
            }

            // CompileScriptFile discards a same-named module even when the build fails.
            if (!m_vm->GetEntitiesForModule(entry.module).empty())
            {
                return "Existing instances own this module name";
            }
            const auto stamp = fs::last_write_time(path, ec);
            if (ec)
            {
                return "Cannot read script modification time";
            }
            const auto size = fs::file_size(path, ec);
            if (ec || size > 4ULL * 1024u * 1024u)
            {
                return "Cannot read script or file exceeds 4 MiB";
            }
            const auto failed = m_failures.find(entry.source);
            if (failed != m_failures.end() && failed->second.stamp == stamp && failed->second.size == size)
            {
                return failed->second.error;
            }
            if (!m_vm->CompileScriptFile(entry.source))
            {
                auto reason = m_vm->GetLastError();
                if (reason.empty())
                {
                    reason = "File compilation failed";
                }
                m_failures[entry.source] = {stamp, size, reason};
                return reason;
            }
            m_failures.erase(entry.source);
            return {};
        }

        // Restrict the existing staged watcher to files with a live declaration, including
        // a compiled file awaiting a corrected class. Never reload other game modules.
        friend class PlayScriptWatch;
        auto FileModulesForPlay() const
        {
            std::map<std::string, std::string> files;
            for (const auto& [id, entry] : m_bindings)
            {
                if (entry.attempted && m_vm->HasCompiledModuleForPlay(entry.module) &&
                    m_vm->GetModuleFilePath(entry.module) == entry.source)
                {
                    files.emplace(entry.module, entry.source);
                }
            }
            return files;
        }

        std::string GetModuleFilePath(const std::string& name) const { return m_vm->GetModuleFilePath(name); }
        const std::string& GetLastError() const { return m_reloadError; }

        bool HotReloadModule(const std::string& name)
        {
            const Path path(GetModuleFilePath(name));
            std::error_code ec;
            m_reloadError = "Unsafe or oversized script file";
            if (std::filesystem::hard_link_count(path, ec) != 1 ||
                std::filesystem::file_size(path, ec) > 4ULL * 1024u * 1024u)
            {
                return false;
            }

            m_reloadError = "Reload would replace another module or script instance";
            if (m_vm->HasCompiledModuleForPlay(name + "$hotreload_stage"))
            {
                return false;
            }
            for (const auto id : m_vm->GetEntitiesForModule(name))
            {
                const auto it = m_bindings.find(id);
                if (it == m_bindings.end() || it->second.module != name ||
                    m_vm->GetScriptGeneration(id) != it->second.generation)
                {
                    return false;
                }
            }
            const bool ok = m_vm->HotReloadModule(name);
            m_reloadError = m_vm->GetLastError();
            if (ok || m_vm->GetLastHotReloadReport().failedAttaches)
            {
                for (auto& [id, entry] : m_bindings)
                {
                    if (!entry.attempted || entry.module != name)
                    {
                        continue;
                    }
                    if (!entry.generation)
                    {
                        entry.attempted = false; // A missing class may now be defined.
                    }
                    else
                    {
                        entry.generation = m_vm->GetScriptGeneration(id);
                        if (!entry.generation)
                        {
                            entry.error = "Re-attachment failed after reload";
                        }
                    }
                }
            }
            return ok;
        }

        void Report(const Path& dir)
        {
            size_t attached = 0, failures = 0;
            std::string message;
            for (const auto& [id, entry] : m_bindings)
            {
                if (entry.generation && !m_vm->IsScriptFaulted(id))
                {
                    ++attached;
                }
                else
                {
                    ++failures;
                    if (message.empty())
                    {
                        message = "Entity " + std::to_string(static_cast<uint32_t>(id)) + " " + entry.module + ": " +
                                  (entry.error.empty() ? "Script fault. See runtime log." : entry.error);
                    }
                }
            }
            Publish(dir, std::to_string(attached) + " " + std::to_string(failures) + "\n" + message.substr(0, 1024));
        }

        void Publish(const Path& dir, const std::string& text)
        {
            if (text == m_report)
            {
                return;
            }
            std::error_code ec;
            const auto status = dir / "Scripts.status";
            if (!SaveFileDurability::PathContainsLinkOrReparseEscape(status) &&
                SaveFileDurability::PublishFileAtomically(status, text, ec))
            {
                m_report = text;
            }
        }

        AngelScriptEngine* m_vm = nullptr;
        Clock::time_point m_next{};
        bool m_trusted = false;
        std::map<EntityID, Binding> m_bindings;
        std::map<std::string, FailedBuild> m_failures;
        std::vector<EntityID> m_pending;
        std::string m_report, m_reloadError;
    };
} // namespace Spark::Templates
