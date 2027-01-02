/**
 * @file StandaloneExport.cpp
 * @brief Stage the installed player and a closed set of runtime content. The
 * source build pipeline separately handles CMake projects and toolchain builds.
 */
#include "StandaloneExport.h"

#include "../Utils/EditorLaunchContext.h"
#include "../Utils/EditorProcessLaunch.h"
#include "../Utils/EditorProcessLaunchText.h"
#include "Core/ModuleSidecar.h"
#include "Core/StandaloneIdentity.h"
#include "Core/StandaloneLayout.h"
#include "Utils/UUID.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include "SceneManager/ReflectedSceneSerializer.h"
#include "Utils/SaveFileDurability.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace SparkEditor::StandaloneExport
{
    namespace
    {
        namespace fs = std::filesystem;
        using LaunchContext::PathToUtf8;
        using Spark::Standalone::RuntimeFile;
        using namespace std::chrono_literals;
#ifdef _WIN32
        constexpr auto Player = "SparkGame.exe";
#else
        constexpr auto Player = "SparkGame";
#endif

        std::string Lower(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return value;
        }

        void CheckPath(const fs::path& path)
        {
            if (!path.is_absolute() || Spark::SaveFileDurability::HasUnsafePathComponents(path, true) ||
                PathToUtf8(path.relative_path()).find(':') != std::string::npos ||
                Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path))
            {
                throw std::runtime_error("Use a local path without traversal, links or junctions: " + PathToUtf8(path));
            }
        }

        bool PrivateName(const fs::path& part)
        {
            const auto name = Lower(PathToUtf8(part));
            return name.starts_with('.') || name == "build" || name == "cache" || name == "caches" ||
                   name == "deriveddatacache" || name == "intermediate" || name == "saved" || name == "autosaves" ||
                   name == "logs" || name == "private" || name == "temp" || name == "local" || name == "userdata" ||
                   name == "scriptcache" || name == "shadercache" || name == "thumbnails" || name == "secrets.json" ||
                   name == "local.json" || name == "settings.json" || name.find(".cache.") != std::string::npos ||
                   name.find(".local.") != std::string::npos || name.find(".private.") != std::string::npos;
        }

        fs::path Validate(const Request& job)
        {
            const auto build = job.projectRoot / "Build";
            const auto output = job.outputRoot.empty() ? build / "Exports" : job.outputRoot;
            for (const auto& path : {job.projectRoot, job.scene, job.engine, job.module, output})
            {
                CheckPath(path);
            }
            CheckPath(build);
            if (!fs::is_directory(job.projectRoot) || !LaunchContext::IsPathWithin(output, build) ||
                LaunchContext::SamePath(output, build))
            {
                throw std::runtime_error("Choose a new export folder below the active project's Build directory.");
            }

            if (!fs::is_regular_file(job.scene))
            {
                throw std::runtime_error("Save the current scene inside the active project before exporting.");
            }
            const auto relative = fs::canonical(job.scene).lexically_relative(fs::canonical(job.projectRoot));
            if (relative.empty() || relative.is_absolute() ||
                std::any_of(relative.begin(), relative.end(), PrivateName) || job.scene.extension() != ".sparkscene" ||
                fs::hard_link_count(job.scene) != 1)
            {
                throw std::runtime_error(
                    "Save the current .sparkscene inside the project, outside build and cache folders.");
            }
            if (!fs::is_regular_file(job.engine) || !fs::is_directory(job.engine.parent_path() / "Shaders"))
            {
                throw std::runtime_error(
                    "Repair the editor installation. SparkEngine and its Shaders folder are required.");
            }

            if (const auto error = LaunchContext::ValidateGameModuleForLaunch(job.module); !error.empty())
            {
                throw std::runtime_error(error);
            }
            if (!LaunchContext::IsPathWithin(job.module, job.projectRoot) &&
                !LaunchContext::SamePath(job.module.parent_path(), job.engine.parent_path() / "Starters"))
            {
                throw std::runtime_error("Select an installed starter or a build inside this project.");
            }
            CheckPath(Spark::ModuleSidecar::SidecarPath(job.module));
            std::string error;
            if (!Spark::ModuleSidecar::ValidateModuleSidecar(job.module, error))
            {
                throw std::runtime_error("Rebuild the module with this SDK or repair the installed starter. " + error);
            }
            return output;
        }

        // Read exactly the saved image. A stale backup, autosave or F5 snapshot is never a substitute.
        std::string ReadScene(const fs::path& path)
        {
            const auto bytes = fs::file_size(path);
            if (!bytes || bytes > Spark::kMaxSceneDocumentBytes)
            {
                throw std::runtime_error("Save a nonempty scene within the 64 MiB scene limit.");
            }
            std::string text(static_cast<size_t>(bytes), '\0');
            std::ifstream input(path, std::ios::binary);
            if (!input.read(text.data(), static_cast<std::streamsize>(bytes)) || input.peek() != EOF || input.bad())
            {
                throw std::runtime_error("Cannot read a stable saved scene. Finish saving, then export again.");
            }
            return text;
        }

        std::set<fs::path> AttachedScripts(const std::string& text, bool allow)
        {
            const Spark::Json::JsonLimits limits{Spark::kMaxSceneDocumentBytes, 128, Spark::kMaxSceneDocumentValues,
                                                 true};
            Spark::Json::Value scene;
            if (!Spark::Json::ParseBounded(text, limits, &scene) || !scene.IsObject() || !scene["entities"].IsArray())
            {
                throw std::runtime_error("The saved scene is malformed. Repair and save it before exporting.");
            }
            std::set<fs::path> scripts;
            bool foundCamera = false;
            const auto& entities = scene["entities"];
            for (size_t i = 0; i < entities.Size(); ++i)
            {
                const auto& components = entities[i]["components"];
                bool transform = false;
                bool camera = false;
                for (size_t j = 0; j < components.Size(); ++j)
                {
                    const auto& component = components[j];
                    const auto& type = component["type"].AsString();
                    transform |= type == "Transform";
                    camera |= type == "Camera";
                    if (type != "Script")
                    {
                        continue;
                    }
                    if (!allow)
                    {
                        throw std::runtime_error(
                            "This scene has scripts. Review their source and enable 'Include and run "
                            "attached scripts' for this export, or remove them and save.");
                    }
                    auto name = component["fields"]["scriptPath"].AsString();
                    std::replace(name.begin(), name.end(), '\\', '/');
                    constexpr std::string_view prefix = "Assets/Scripts/";
                    if (!name.starts_with(prefix) || !name.ends_with(".as") || name.size() <= prefix.size() + 3 ||
                        name.find_first_of("/:$<>\"|?*", prefix.size()) != std::string::npos ||
                        name.find('\0') != std::string::npos)
                    {
                        throw std::runtime_error("Each Script must reference Assets/Scripts/<file>.as.");
                    }
                    auto path = LaunchContext::PathFromUtf8(name);
                    if (PrivateName(path.filename()))
                    {
                        throw std::runtime_error("Rename the private script before exporting: " + name);
                    }
                    scripts.insert(std::move(path));
                }
                foundCamera |= transform && camera;
            }
            if (!foundCamera)
            {
                throw std::runtime_error("Add a camera with a transform and save the scene. For Empty Project, "
                                         "open Scenes/RuntimePreview.sparkscene to export the preview.");
            }
            return scripts;
        }

        // Keep the publication list separate from the child process's writes. In
        // particular, never publish its logs, settings overrides or shader caches.
        struct Payload
        {
            fs::path directory;
            std::vector<fs::path> files;

            void Copy(const fs::path& source, const fs::path& relative)
            {
                CopyPackageFile(source, RuntimeFile(relative));
            }

            void CopyPackageFile(const fs::path& source, const fs::path& relative)
            {
                CheckPath(source);
                if (!fs::is_regular_file(source))
                {
                    throw std::runtime_error("Missing runtime file: " + PathToUtf8(source));
                }
                const auto target = directory / relative;
                fs::create_directories(target.parent_path());
                fs::copy_file(source, target, fs::copy_options::none);
                files.push_back(relative);
            }

            void Write(const fs::path& name, const std::string& text)
            {
                const auto relative = RuntimeFile(name);
                std::error_code error;
                if (!Spark::SaveFileDurability::WriteStagingFile(directory / relative, text, error))
                {
                    throw std::runtime_error("Cannot write " + PathToUtf8(relative) + ". " + error.message());
                }
                files.push_back(relative);
            }

            void Tree(const fs::path& root, const fs::path& folder, std::string_view formats)
            {
                const auto source = root / folder;
                CheckPath(source);
                if (!fs::exists(source))
                {
                    return;
                }
                for (fs::recursive_directory_iterator it(source), end; it != end; ++it)
                {
                    const auto& path = it->path();
                    const auto name = Lower(PathToUtf8(path.filename()));
                    if (PrivateName(path.filename()) || name == "scripts" || name == "visualscripts")
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (Spark::SaveFileDurability::IsLinkOrReparsePoint(path))
                    {
                        throw std::runtime_error("Remove links from runtime content: " + PathToUtf8(path));
                    }
                    if (it->is_directory())
                    {
                        continue;
                    }
                    const auto ext = Lower(PathToUtf8(path.extension()));
                    if (!ext.empty() && formats.find("|" + ext + "|") != std::string_view::npos)
                    {
                        if (!it->is_regular_file() || fs::hard_link_count(path) != 1)
                        {
                            throw std::runtime_error("Use a regular, unlinked asset: " + PathToUtf8(path));
                        }
                        Copy(path, path.lexically_relative(root));
                    }
                }
            }
        };

        // This project metadata stays outside Assets and Build. Keep it when moving a project.
        std::string ReadGameId(const fs::path& path)
        {
            CheckPath(path);
            if (fs::symlink_status(path).type() == fs::file_type::not_found)
            {
                return {};
            }
            if (fs::is_regular_file(path) && fs::hard_link_count(path) == 1)
            {
                std::ifstream input(path, std::ios::binary);
                char bytes[35]{};
                input.read(bytes, sizeof(bytes));
                if (input.eof() && !input.bad())
                {
                    std::string id(bytes, static_cast<size_t>(input.gcount()));
                    if (id.ends_with("\r\n"))
                    {
                        id.resize(id.size() - 2);
                    }
                    else if (id.ends_with('\n'))
                    {
                        id.pop_back();
                    }
                    if (Spark::Standalone::ValidGameId(id))
                    {
                        return id;
                    }
                }
            }
            throw std::runtime_error("Restore the project's original .spark-game-id before exporting.");
        }

        // Publish the new identity only after the payload passed verification. Concurrent exports
        // must never overwrite a competing ID and split later releases across two save directories.
        void PublishGameId(const fs::path& path, const fs::path& scratch, const std::string& id)
        {
            CheckPath(path);
            const auto staged = scratch / "GameId.tmp";
            std::error_code error;
            if (!Spark::SaveFileDurability::WriteStagingFile(staged, id + "\n", error))
            {
                throw std::runtime_error("Could not stage the project save identity: " + error.message());
            }
#ifdef _WIN32
            if (!MoveFileExW(staged.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Could not create .spark-game-id. Check the project and retry.");
#else
            fs::create_hard_link(staged, path);
            fs::remove(staged);
#endif
        }

        std::string Stage(const Request& job, Payload& game, const std::string& scene, const std::string& id)
        {
            const auto scripts = AttachedScripts(scene, job.includeScripts);
            const auto bin = job.engine.parent_path();
            game.Copy(job.engine, Player);
            game.Copy(job.module, job.module.filename());
            const auto abi = Spark::ModuleSidecar::SidecarPath(job.module);
            game.Copy(abi, abi.filename());
            game.Write("Startup.sparkscene", scene);

            Spark::Json::Value module;
            module["name"] = Spark::Json::Value(PathToUtf8(job.module.stem()));
            module["path"] = Spark::Json::Value(PathToUtf8(job.module.filename()));
            module["loadOrder"] = Spark::Json::Value(1000);
            Spark::Json::Value manifest;
            manifest["modules"] = Spark::Json::Value::MakeArray();
            manifest["modules"].PushBack(std::move(module));
            game.Write("spark.modules.json", Spark::Json::Stringify(manifest));
            const auto marker = Spark::Standalone::Marker(id, !scripts.empty()) + "\n";
            game.Write("SparkStandalone.json", marker);

            // Never copy a project Config tree, module neighbors, user preferences or editor tooling.
            game.Tree(job.projectRoot, "Assets",
                      "|.obj|.mtl|.gltf|.glb|.bin|.fbx|.dds|.png|.jpg|.jpeg|.tga|.bmp|.hdr|.exr|.ktx2|.wav|.ogg|.mp3|"
                      ".flac|.json|.ttf|.otf|.sparkmesh|.sparkmaterial|.sparkprefab|.sparkanim|");
            const auto beforeShaders = game.files.size();
            game.Tree(bin, "Shaders", "|.hlsl|.hlsli|.fx|.glsl|.cso|.dxil|.spv|.metal|.metallib|");
            if (game.files.size() == beforeShaders)
            {
                throw std::runtime_error("Repair the editor installation. No runtime shaders were found.");
            }
            for (const auto& script : scripts)
            {
                const auto source = job.projectRoot / script;
                CheckPath(source);
                if (!fs::is_regular_file(source) || fs::hard_link_count(source) != 1 ||
                    fs::file_size(source) > 4ULL * 1024u * 1024u)
                {
                    throw std::runtime_error("Provide an unlinked script up to 4 MiB: " + PathToUtf8(script));
                }
                game.Copy(source, script);
            }

            for (const auto* file : {"Resources/Config/settings.ini", "Resources/Config/controls.cfg"})
            {
                if (fs::exists(bin / file))
                {
                    game.Copy(bin / file, file);
                }
            }
#ifdef __linux__
            // Never sweep the prefix's lib/ or copy a system library from the build machine.
            constexpr const char* runtimeFiles[] = {
                "LICENSE.txt",
                "THIRD_PARTY_NOTICES.txt",
#ifdef SPARK_SDL2_AVAILABLE
                Spark::Standalone::LinuxSdl,
#endif
            };
            for (const auto* file : runtimeFiles)
            {
                const auto source = bin.parent_path() / file;
                CheckPath(source);
                if (!fs::is_regular_file(source) || fs::file_size(source) == 0 || fs::hard_link_count(source) != 1)
                {
                    throw std::runtime_error("Repair the Linux runtime installation. Missing or unsafe file: " +
                                             PathToUtf8(source));
                }
                game.CopyPackageFile(source, file);
            }
#else
            for (const auto* file : {"LICENSE.txt", "THIRD_PARTY_NOTICES.txt"})
                if (fs::exists(bin.parent_path() / file))
                    game.Copy(bin.parent_path() / file, file);
#endif
#ifdef _WIN32
            game.Copy(bin / "SparkRuntime.dll", "SparkRuntime.dll");
            // Match the redist names installed by InstallRequiredSystemLibraries.
            for (const auto* file :
                 {"vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
                  "msvcp140_atomic_wait.dll", "msvcp140_codecvt_ids.dll", "concrt140.dll", "vccorlib140.dll"})
                if (fs::exists(bin / file))
                    game.Copy(bin / file, file);
#endif
            return marker;
        }

        std::wstring Argument(const fs::path& path)
        {
#ifdef _WIN32
            return Detail::QuoteWindowsArgument(path.native());
#else
            std::wstring decoded;
            if (!Detail::DecodeUtf8(PathToUtf8(path), decoded))
            {
                throw std::runtime_error("Select an export directory with a valid UTF-8 path.");
            }
            return Detail::QuotePosixArgument(decoded);
#endif
        }

        void Verify(const fs::path& game)
        {
            const auto player = game / Player;
            const auto receipt = game.parent_path() / "Launch.verified";
            if (fs::symlink_status(receipt).type() != fs::file_type::not_found)
            {
                throw std::runtime_error("The launch receipt already exists. Export again to start a fresh check.");
            }
            const auto command = Argument(player) +
                                 L" -headless -test-frames 8 -threads 2 -no-subprocess -verifyStandalone " +
                                 Argument(receipt);
            OwnedEditorProcess child;
            auto launch = LaunchOwnedEditorProcess(player, command, game, /*inferManifest=*/false);
            if (!launch.success)
            {
                throw std::runtime_error("Cannot start the exported player. " + launch.error);
            }
            if (!child.Adopt(std::move(launch)))
            {
                throw std::runtime_error("Could not track the exported player for verification.");
            }

            unsigned long code = 0;
            const auto deadline = std::chrono::steady_clock::now() + 45s;
            while (!child.Poll(code))
            {
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    (void)child.Stop();
                    throw std::runtime_error(
                        "Player verification timed out after 45 seconds. Check this scene with F5.");
                }
                std::this_thread::sleep_for(40ms);
            }
            if (code != 0)
            {
                throw std::runtime_error("Player exited with code " + std::to_string(code) +
                                         ". Check the saved gameplay camera, module and scripts with F5.");
            }
            CheckPath(receipt);
            constexpr std::string_view expected = "SPARK_STANDALONE_VERIFIED\n";
            std::string contents(expected.size(), '\0');
            if (!fs::is_regular_file(receipt) || fs::hard_link_count(receipt) != 1 ||
                fs::file_size(receipt) != expected.size() ||
                !std::ifstream(receipt, std::ios::binary)
                     .read(contents.data(), static_cast<std::streamsize>(contents.size())) ||
                contents != expected)
            {
                throw std::runtime_error("The player did not confirm loading this scene and updating its game module. "
                                         "Repair the installation or check the scene with F5.");
            }
        }

        struct FreshDirectory
        {
            fs::path path;
            explicit FreshDirectory(fs::path target) : path(std::move(target))
            {
                if (!fs::create_directory(path))
                {
                    throw std::runtime_error("Export folder already exists. Retry to create a different folder.");
                }
            }
            ~FreshDirectory()
            {
                if (!path.empty() && !Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path))
                {
                    std::error_code ignored;
                    fs::remove_all(path, ignored);
                }
            }
        };
    } // namespace

    Result Export(const Request& job)
    {
        try
        {
            const auto output = Validate(job);
            const auto scene = ReadScene(job.scene);
            const auto suffix = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
            fs::create_directories(output);
            CheckPath(output);
            FreshDirectory scratch(output / (".verify-" + suffix));
            Payload game{scratch.path / "Game", {}};
            const auto identity = job.projectRoot / ".spark-game-id";
            const auto prior = ReadGameId(identity);
            const auto id =
                prior.empty() ? Spark::UUID::Generate().ToString() + Spark::UUID::Generate().ToString() : prior;
            const auto marker = Stage(job, game, scene, id);
            const auto runtime = (game.directory / RuntimeFile(Player)).parent_path();
            Verify(runtime);

            // Promote only the planned files. A child may have generated logs,
            // caches or private overrides alongside them during verification.
            CheckPath(job.scene);
            if (scene != ReadScene(job.scene) || scene != ReadScene(runtime / "Startup.sparkscene"))
            {
                throw std::runtime_error("The saved scene changed during verification. Save again and retry.");
            }
            CheckPath(output);
            FreshDirectory product(output / ("SparkGame-" + suffix));
            for (const auto& relative : game.files)
            {
                const auto source = game.directory / relative;
                CheckPath(source);
                if (!fs::is_regular_file(source) || fs::hard_link_count(source) != 1)
                {
                    throw std::runtime_error("Verification changed the package. Check " + PathToUtf8(relative));
                }
                const auto target = product.path / relative;
                fs::create_directories(target.parent_path());
                if (fs::symlink_status(target).type() != fs::file_type::not_found)
                {
                    throw std::runtime_error("Refusing to replace an existing file: " + PathToUtf8(target));
                }
                fs::rename(source, target);
            }
            const auto publishedMarker = product.path / RuntimeFile("SparkStandalone.json");
            if (fs::file_size(publishedMarker) != marker.size() || ReadScene(publishedMarker) != marker)
            {
                throw std::runtime_error("The standalone marker changed during verification. Export again.");
            }
            if (prior.empty())
            {
                PublishGameId(identity, scratch.path, id);
            }
            else if (ReadGameId(identity) != prior)
            {
                throw std::runtime_error("The project save identity changed during verification. Export again.");
            }
            Result result{true, product.path, product.path / RuntimeFile(Player), {}};
            product.path.clear();
            return result;
        }
        catch (const std::exception& failure)
        {
            return {false, {}, {}, failure.what()};
        }
    }

    bool Launch(const Result& result, std::string& error)
    {
        try
        {
            if (!result.success || result.executable != result.directory / RuntimeFile(Player))
            {
                throw std::runtime_error("Export and verify the game first.");
            }
            CheckPath(result.executable);
            const auto runtime = result.executable.parent_path();
            if (!fs::is_regular_file(runtime / "SparkStandalone.json"))
            {
                throw std::runtime_error("The standalone marker is missing. Export the game again.");
            }
            const auto child = LaunchEditorProcess(result.executable, Argument(result.executable), runtime,
                                                   /*inferManifest=*/false);
            if (!child.success)
            {
                throw std::runtime_error(child.error);
            }
            CloseEditorProcessHandles(child.processHandle, child.jobHandle);
            return true;
        }
        catch (const std::exception& failure)
        {
            error = failure.what();
            return false;
        }
    }
} // namespace SparkEditor::StandaloneExport
