/**
 * @file GameModuleSelectorProject.h
 * @brief Resolve F5 against a bounded, non-executing module scan.
 *
 * Editor thread, on demand. The manifest is a selector, never a source of
 * additional library paths. The caller owns the candidates and validates the
 * selected image and its ABI sidecar again immediately before launch.
 */
#pragma once

#include "../Utils/EditorLaunchContext.h"
#include "../Utils/EditorProcessLaunchText.h"
#include <Spark/JsonUtils.h>
#include <cwchar>
#include <fstream>

namespace SparkEditor::ProjectPlay
{
    namespace fs = std::filesystem;

    inline fs::path NativeModule(std::string_view name)
    {
#ifdef _WIN32
        return LaunchContext::PathFromUtf8(std::string(name) + ".dll");
#elif defined(__APPLE__)
        return LaunchContext::PathFromUtf8("lib" + std::string(name) + ".dylib");
#else
        return LaunchContext::PathFromUtf8("lib" + std::string(name) + ".so");
#endif
    }

    inline bool ReadModuleReference(const fs::path& projectRoot, fs::path& reference, std::string& error)
    {
        reference.clear();
        const fs::path manifest = projectRoot / "spark.modules.json";
        std::error_code ec;
        const auto status = fs::symlink_status(manifest, ec);
        if (status.type() == fs::file_type::not_found)
        {
            return true;
        }

        // Match ModuleManager's 1 MiB budget, including a size change while reading.
        constexpr size_t maxBytes = 1024ULL * 1024;
        error = "Cannot read spark.modules.json. Check the file or select a module in Game Module Selector.";
        if (ec || !fs::is_regular_file(status))
        {
            return false;
        }
        const auto size = fs::file_size(manifest, ec);
        if (ec || size > maxBytes)
        {
            return false;
        }
        std::ifstream input(manifest, std::ios::binary);
        std::string text(static_cast<size_t>(size) + 1, '\0');
        input.read(text.data(), static_cast<std::streamsize>(text.size()));
        if (input.bad() || input.gcount() != static_cast<std::streamsize>(size))
        {
            return false;
        }
        text.pop_back();

        Spark::Json::Value document;
        const Spark::Json::JsonLimits limits{maxBytes, 16, 8192, true};
        error = "Invalid spark.modules.json. Fix the module path or choose a game in Game Module Selector.";
        if (!Spark::Json::ParseBounded(text, limits, &document) || !document.IsObject())
        {
            return false;
        }
        const auto& modules = document["modules"];
        if (!modules.IsArray() || modules.Size() != 1)
        {
            error = "The manifest must identify one game for F5. Choose a module in Game Module Selector.";
            return false;
        }
        const auto& entry = modules[size_t{0}];
        if (!entry.IsObject() || !entry["path"].IsString())
        {
            return false;
        }
        const auto& path = entry["path"].AsString();
        std::wstring decoded;
        if (path.empty() || path.find('\0') != std::string::npos || !Detail::DecodeUtf8(path, decoded))
        {
            return false;
        }

        reference = LaunchContext::PathFromUtf8(path).lexically_normal();
        if (reference.empty() || reference.filename().empty() || *reference.begin() == "..")
        {
            return false;
        }

        // Project templates declare Target.dll on every platform. Use the
        // CMake host naming convention without mapping the module for a probe.
        std::string extension = LaunchContext::PathToUtf8(reference.extension());
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension != ".dll" && extension != ".dylib" && extension != ".so")
        {
            return false;
        }
        std::string stem = LaunchContext::PathToUtf8(reference.stem());
        if (extension != ".dll" && stem.starts_with("lib") && stem.size() > 3)
        {
            stem.erase(0, 3);
        }
        reference.replace_filename(NativeModule(stem));
        error.clear();
        return true;
    }

    /// A qualified path must match exactly. For a bare starter DLL, prefer a
    /// project build over a matching editor binary. Never guess between builds.
    inline std::optional<size_t> SelectModule(const fs::path& projectRoot, const std::vector<fs::path>& candidates,
                                              std::string& error, std::string_view projectTarget = {},
                                              const fs::path& starter = {})
    {
        error.clear();
        if (!LaunchContext::IsDirectory(projectRoot))
        {
            error = "Open a project to play it with F5.";
            return std::nullopt;
        }

        fs::path reference;
        if (!ReadModuleReference(projectRoot, reference, error))
        {
            return std::nullopt;
        }

        const auto root = LaunchContext::CanonicalPath(projectRoot);
        const auto requested = (root / reference).lexically_normal();
        auto equalPath = [](const fs::path& a, const fs::path& b)
        {
#ifdef _WIN32
            return _wcsicmp(a.c_str(), b.c_str()) == 0;
#else
            return a == b;
#endif
        };
        // A generated project can share a name with another starter or sample.
        // Only the template descriptor can select a bundled fallback in that case.
        const bool generated =
            !starter.empty() && !projectTarget.empty() && equalPath(reference, NativeModule(projectTarget));
        std::optional<size_t> match;
        bool inProject = false;
        bool ambiguous = false;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            const auto& module = candidates[i];
            if (!reference.empty())
            {
                if (equalPath(module, requested))
                {
                    return i;
                }
                if (reference.has_parent_path() || !equalPath(module.filename(), reference))
                {
                    continue;
                }
            }
            const bool local = LaunchContext::IsPathWithin(module, root);
            if (!local && (generated || reference.empty() || inProject))
            {
                continue;
            }
            if (match && local == inProject)
            {
                ambiguous = true;
                continue;
            }
            match = i;
            inProject = local;
            ambiguous = false;
        }

        if (ambiguous)
        {
            error = "Several builds match. Choose the intended one in Game Module Selector, then press F5.";
            return std::nullopt;
        }
        // CopyTemplate renames the module target and its manifest entry, but
        // keeps the stable template ID. Only that unchanged generated reference
        // may fall back to the corresponding bundled, sidecar-screened starter.
        if (!match && generated)
        {
            match = LaunchContext::FindSelectedModuleIndex(candidates, starter);
        }
        if (!match)
        {
            const auto name = reference.empty() ? "project game" : LaunchContext::PathToUtf8(reference.filename());
            error = "No compatible build of " + name + ". Build the project or choose a game in Game Module Selector.";
        }
        return match;
    }
} // namespace SparkEditor::ProjectPlay
