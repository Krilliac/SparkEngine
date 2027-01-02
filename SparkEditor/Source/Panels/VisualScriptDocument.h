/**
 * @file VisualScriptDocument.h
 * @brief Project-local graph drafts and generated AngelScript, without an editor VM.
 *
 * Owned by one panel on the editor thread. Retains the exact bytes of the loaded/saved
 * graph for external-edit detection. Disk access and compilation run only on user actions.
 */
#pragma once

#include <cstdint>
#include "VisualScriptStarters.h"
#include "Engine/Scripting/VisualScriptCompiler.h"
#include "Engine/Scripting/VisualScriptGraphIO.h"
#include "Utils/FileUtils.h"
#include "Utils/HashFNV1a.h"
#include "Utils/SaveFileDurability.h"

#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace SparkEditor
{
    class VisualScriptDocument
    {
        using Graph = Spark::Scripting::VisualScriptGraph;
        using IO = Spark::Scripting::VisualScriptGraphIO;
        using Path = std::filesystem::path;
        using Snapshot = std::optional<std::string>;
        static constexpr size_t kMaxScriptBytes = 4ULL * 1024u * 1024u; // PlayScriptBindings

        enum class Action : std::uint8_t
        {
            Load,
            ImportGenerated,
            Save
        };

      public:
        /// New graphs must not inherit the old draft's path or authority to replace that file.
        Graph NewGraph(VisualScriptStarter starter)
        {
            *this = {};
            return MakeVisualScriptStarter(starter);
        }

        static std::string ScriptPath(const std::string& name) { return "Assets/Scripts/" + name + ".as"; }

        /// Legacy graphs are imported as unsaved copies. No ownership changes until the entire read succeeds.
        std::expected<Graph, std::string> Load(const Path& project, const std::string& name,
                                               bool importGenerated = false)
        {
            const auto path = GraphPath(project, name, importGenerated ? Action::ImportGenerated : Action::Load);
            if (!path)
            {
                return std::unexpected(path.error());
            }
            auto bytes = ReadExisting(*path, IO::kMaxFileBytes);
            if (!bytes)
            {
                return std::unexpected(bytes.error());
            }
            auto& snapshot = *bytes;
            if (!snapshot)
            {
                return std::unexpected("No graph named " + name + ".vscript in Assets/Scripts" +
                                       (importGenerated ? "/Generated." : "."));
            }

            auto graph = IO::Parse(*snapshot);
            if (!graph)
            {
                return std::unexpected(graph.error());
            }
            if (graph->className != name)
            {
                return std::unexpected("The filename must match the graph class " + graph->className + ".");
            }

            for (const auto& variable : graph->variables)
            {
                if (variable.defaultValue.find('\0') != std::string::npos)
                {
                    return std::unexpected("Remove the embedded NUL from the default of " + variable.name + ".");
                }
            }
            if (importGenerated)
            {
                const auto stem = name.starts_with("VS_") && name.size() > 3 ? name.substr(3) : name;
                graph->className = "VS_" + stem.substr(0, 64);
                // Saving the copy must use new-file collision checks, even if the same document
                // previously loaded the destination graph.
                m_path.clear();
                m_bytes.clear();
            }
            else
            {
                m_path = *path;
                m_bytes = std::move(*snapshot);
            }
            return graph;
        }

        /// Returns the exact published source, or an empty string for a draft save.
        /// Preflight both destinations before committing either. Each rename is atomic.
        std::expected<std::string, std::string> Save(const Path& project, const Graph& graph, bool generate,
                                                     bool debug = false)
        {
            const auto& name = graph.className;
            const auto path = GraphPath(project, name, Action::Save);
            if (!path)
            {
                return std::unexpected(path.error());
            }
            if (!m_path.empty() && m_path.parent_path() != path->parent_path())
            {
                return std::unexpected("This graph belongs to another project. Reopen that project to save it.");
            }

            auto bytes = IO::Serialize(graph);
            auto draft = IO::Parse(bytes);
            if (!draft)
            {
                return std::unexpected(draft.error());
            }

            std::string source;
            if (generate)
            {
                auto compiled = Spark::Scripting::VisualScriptCompiler::Compile(*draft, debug);
                if (!compiled.success)
                {
                    std::string message = "Graph compilation failed.";
                    for (const auto& error : compiled.errors)
                    {
                        message += "\n" + error;
                    }
                    return std::unexpected(std::move(message));
                }
                source = Stamp(name, compiled.angelScriptSource) + compiled.angelScriptSource;
                if (source.size() > kMaxScriptBytes)
                {
                    return std::unexpected("Generated script exceeds the 4 MiB play limit. Simplify the graph.");
                }
            }

            const auto current = ReadExisting(*path, IO::kMaxFileBytes);
            if (!current)
            {
                return std::unexpected(current.error());
            }
            const bool tracked = *path == m_path;
            const auto& onDisk = *current;
            if (tracked ? onDisk != m_bytes : onDisk.has_value())
            {
                return std::unexpected(name + ".vscript exists or changed on disk. Load it or choose a new name.");
            }

            const auto script = path->parent_path() / (name + ".as");
            Snapshot previous;
            if (generate || !tracked)
            {
                auto existing = ReadExisting(script, kMaxScriptBytes);
                if (!existing)
                {
                    return std::unexpected(existing.error());
                }
                previous = std::move(*existing);
                if (previous && (!tracked || !IsGenerated(name, *previous)))
                {
                    return std::unexpected(name + ".as is unrelated or hand-edited. Choose a new graph name.");
                }
            }
            if (generate)
            {
                const auto native = Spark::FileUtils::TryPathToNarrow(script);
                if (!native || Spark::FileUtils::PathFromUtf8(*native) != script)
                {
                    return std::unexpected("The runtime cannot open this script path. Use a compatible project path.");
                }
            }

            if (!tracked || bytes != m_bytes)
            {
                if (const auto error = Write(*path, bytes); !error.empty())
                {
                    return std::unexpected(error);
                }
                m_path = *path;
                m_bytes = std::move(bytes);
            }

            // A draft can be newer than the last successful compile. Keep it on a script
            // write failure, and never report successful generation or attach stale code.
            if (generate)
            {
                const auto latest = ReadExisting(script, kMaxScriptBytes);
                if (!latest || *latest != previous)
                {
                    return std::unexpected("Graph saved. Script changed during save. Inspect " + name + ".as.");
                }
                if (!previous || *previous != source)
                {
                    if (const auto error = Write(script, source); !error.empty())
                    {
                        return std::unexpected("Graph saved. " + error);
                    }
                }
            }
            return source;
        }

      private:
        static std::expected<Path, std::string> GraphPath(const Path& project, const std::string& name, Action action)
        {
            namespace fs = std::filesystem;
            namespace durability = Spark::SaveFileDurability;
            const bool legacy = action == Action::ImportGenerated;
            if (!legacy && (!name.starts_with("VS_") || name.size() <= 3 || name.size() > 67))
            {
                return std::unexpected("Use VS_ followed by 1 to 64 letters, digits or underscores.");
            }
            if (name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
                std::string::npos)
            {
                return std::unexpected("Enter the graph name without a path or extension.");
            }
            auto directory = project / "Assets" / "Scripts";
            if (legacy)
            {
                directory /= "Generated";
            }
            auto path = IO::ScriptFilePath(directory, name, ".vscript");
            if (!path)
            {
                return std::unexpected(path.error());
            }

            std::error_code ec;
            if (!project.is_absolute() || durability::HasUnsafePathComponents(project, true) ||
                !fs::is_directory(project, ec) || fs::canonical(project, ec) != project || ec)
            {
                return std::unexpected("Open a project in a local directory before saving or loading a graph.");
            }
            if (durability::PathContainsLinkOrReparseEscape(directory))
            {
                return std::unexpected("Assets/Scripts must be inside the project without links or junctions.");
            }
            if (action == Action::Save)
            {
                fs::create_directories(directory, ec);
            }
            if (ec || !fs::is_directory(directory, ec) || durability::PathContainsLinkOrReparseEscape(directory) ||
                fs::canonical(directory, ec) != directory || ec)
            {
                return std::unexpected(legacy ? "Cannot access Assets/Scripts/Generated. Check the original folder."
                                              : "Cannot access Assets/Scripts. Check the folder and its permissions.");
            }
            return path;
        }

        static std::expected<Snapshot, std::string> ReadExisting(const Path& path, size_t limit)
        {
            namespace fs = std::filesystem;
            const auto name = path.filename().string();
            if (Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path))
            {
                return std::unexpected(name + " is a link or junction. Choose a different name.");
            }

            std::error_code ec;
            const auto status = fs::symlink_status(path, ec);
            if (status.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory))
            {
                return Snapshot{};
            }
            if (ec || !fs::is_regular_file(status) || fs::hard_link_count(path, ec) != 1 || ec ||
                fs::canonical(path, ec) != path || ec)
            {
                return std::unexpected("Cannot safely open " + name + ". Check permissions and links.");
            }
            const auto size = fs::file_size(path, ec);
            if (ec || size > limit)
            {
                return std::unexpected(name + " is unreadable or too large.");
            }
            std::ifstream file(path, std::ios::binary);
            std::string bytes(static_cast<size_t>(size), '\0');
            if (!file.read(bytes.data(), static_cast<std::streamsize>(size)) ||
                file.peek() != std::char_traits<char>::eof() || file.bad())
            {
                return std::unexpected("Cannot read a complete copy of " + name + ". Retry after checking the file.");
            }
            return Snapshot{std::move(bytes)};
        }

        // A draft-only save must not erase evidence of edits to the last published
        // script. This checksum detects edits across restarts. It grants no execution trust.
        static std::string Stamp(const std::string& name, std::string_view body)
        {
            return "// SparkEditor " + name + ".vscript " + std::to_string(Spark::FNV1a64(body)) + "\n";
        }

        static bool IsGenerated(const std::string& name, std::string_view bytes)
        {
            const auto newline = bytes.find('\n');
            if (newline == std::string_view::npos)
            {
                return false;
            }
            const auto body = bytes.substr(newline + 1);
            return bytes.substr(0, newline + 1) == Stamp(name, body) &&
                   body.starts_with("// Auto-generated by SparkEngine Visual Script Compiler\n// Class: " + name +
                                    "\n");
        }

        static std::string Write(const Path& path, std::string_view bytes)
        {
            std::error_code ec;
            auto temporary = path;
            temporary += ".tmp";
            if (std::filesystem::symlink_status(temporary, ec).type() != std::filesystem::file_type::not_found)
            {
                return "Check the existing staging file " + temporary.filename().string() + " before retrying.";
            }
            if (!Spark::SaveFileDurability::WriteFileAtomically(path, bytes, false, ec))
            {
                return "Could not write " + path.filename().string() + ". " + ec.message();
            }
            if (ec)
            {
                return path.filename().string() + " was replaced but disk sync failed. Reload before continuing.";
            }
            return {};
        }

        Path m_path;
        std::string m_bytes;
    };
} // namespace SparkEditor
