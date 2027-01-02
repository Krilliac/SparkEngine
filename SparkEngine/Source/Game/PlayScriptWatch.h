/**
 * @file PlayScriptWatch.h
 * @brief Tracks script changes during a starter play session.
 */
#pragma once

#include "Utils/SaveFileDurability.h"
#include <chrono>
#include <filesystem>
#include <map>
#include <string>

namespace Spark::Templates
{
    // A play session may reload only file-backed modules the VM already compiled.
    // Never discover or execute new code just because it appeared in the project.
    class PlayScriptWatch
    {
      public:
        using Clock = std::chrono::steady_clock;
        template <typename VM>
        void Poll(VM* vm, const std::filesystem::path& root, const std::filesystem::path& scene,
                  Clock::time_point now = Clock::now())
        {
            namespace fs = std::filesystem;
            if (now < m_next)
            {
                return;
            }
            m_next = now + std::chrono::milliseconds(350);
            const auto dir = scene.parent_path();
            std::error_code ec;
            const auto control = dir / "Reload.enabled";
            if (!fs::is_regular_file(control, ec) || SaveFileDurability::PathContainsLinkOrReparseEscape(control))
            {
                m_lastReport.clear();
                return;
            }
            const auto scripts = root / "Assets" / "Scripts";
            std::size_t watched = 0;
            if (vm)
            {
                // Snapshot names before a reload can modify the VM's tables.
                const auto modules = vm->FileModulesForPlay();
                for (const auto& [name, source] : modules)
                {
                    const fs::path path(source);
                    const auto relative = path.lexically_relative(scripts);
                    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
                        path.extension() != ".as" || SaveFileDurability::HasUnsafePathComponents(path, true) ||
                        SaveFileDurability::PathContainsLinkOrReparseEscape(path))
                    {
                        continue;
                    }
                    ++watched;
                    auto& state = m_modules[name];
                    const auto stamp = fs::last_write_time(path, ec);
                    if (ec || !fs::is_regular_file(path, ec))
                    {
                        if (!state.missing)
                        {
                            Failure("File missing: " + name + ". Restore it to resume.");
                        }
                        state.missing = true;
                        continue;
                    }
                    if (state.path != path)
                    {
                        state = {path, stamp};
                        continue;
                    }
                    if (state.missing || state.pending != stamp)
                    {
                        state.pending = stamp;
                        state.missing = false;
                        state.changed = true;
                        continue;
                    }
                    if (!state.changed || vm->GetModuleFilePath(name) != source)
                    {
                        continue;
                    }
                    // Two consecutive polls agree. Retry failed compiles only after a new save.
                    state.changed = false;
                    if (vm->HotReloadModule(name))
                    {
                        ++m_reloads;
                        m_message = "Reloaded " + name;
                    }
                    else
                    {
                        Failure(name + ": " + vm->GetLastError());
                    }
                }
            }
            const auto report = std::to_string(watched) + " " + std::to_string(m_reloads) + " " +
                                std::to_string(m_errors) + "\n" + (vm ? m_message : "Script runtime unavailable");
            const auto status = dir / "Reload.status";
            if (report != m_lastReport && !SaveFileDurability::PathContainsLinkOrReparseEscape(status) &&
                SaveFileDurability::PublishFileAtomically(status, report, ec))
            {
                m_lastReport = report;
            }
        }

      private:
        void Failure(const std::string& error)
        {
            ++m_errors;
            m_message = error.substr(0, 1024);
        }
        struct State
        {
            std::filesystem::path path;
            std::filesystem::file_time_type pending{};
            bool missing = false;
            bool changed = false;
        };
        std::map<std::string, State> m_modules;
        Clock::time_point m_next{};
        unsigned m_reloads = 0, m_errors = 0;
        std::string m_message, m_lastReport;
    };
} // namespace Spark::Templates
