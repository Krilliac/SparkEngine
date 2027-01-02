/**
 * @file ModSystemLifecycle.cpp
 * @brief ModSystem load and unload: dependency ordering, the script-content refusal and
 *        the guarded OnModLoaded / OnModUnloaded callbacks.
 *
 * Discovery (ScanForMods) and the queries live in ModSystem.cpp, manifest and config I/O
 * in ModSystemIO.cpp. This file is the only one that dispatches subscriber callbacks
 * through SPARK_GUARDED_UPDATE, so the discovery path links without the fault isolator.
 */

#include "ModSystem.h"
#include "ArchiveResourceProvider.h"
#include "HeldHandles.h"
#include "../../Core/EngineContext.h"
#include "../../Core/FaultIsolation.h"
#include "../../Utils/FileUtils.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace Spark
{

    namespace
    {
        enum class ModScriptScan : std::uint8_t
        {
            None,   ///< No script content found
            Found,  ///< A Scripts/ directory or an .as file is present
            Unknown ///< The tree could not be fully inspected (fail closed)
        };

        /// Upper bound on directory entries inspected per mod; a larger tree is refused.
        constexpr size_t kMaxModEntriesInspected = 20'000;

        /// Case-insensitive comparison of a path component in its native encoding against a
        /// lower-case ASCII literal. Working on native() avoids path::string(), which on
        /// Windows converts UTF-16 to the ANSI code page and throws for any character that
        /// code page cannot represent (e.g. a Japanese file name on an en-US machine).
        /// Non-ASCII characters simply never match.
        bool NativeEqualsAsciiNoCase(const std::filesystem::path::string_type& native, std::string_view lowerAscii)
        {
            using CharT = std::filesystem::path::value_type;
            if (native.size() != lowerAscii.size())
            {
                return false;
            }
            for (size_t i = 0; i < native.size(); ++i)
            {
                CharT c = native[i];
                if (c >= static_cast<CharT>('A') && c <= static_cast<CharT>('Z'))
                {
                    c = static_cast<CharT>(c - static_cast<CharT>('A') + static_cast<CharT>('a'));
                }
                if (c != static_cast<CharT>(static_cast<unsigned char>(lowerAscii[i])))
                {
                    return false;
                }
            }
            return true;
        }

        bool IsPlainEntry(const std::filesystem::path& path, std::filesystem::file_type type)
        {
            if (type != std::filesystem::file_type::directory && type != std::filesystem::file_type::regular)
            {
                return false;
            }
#ifdef _WIN32
            const DWORD attributes = ::GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
#else
            (void)path;
            return true;
#endif
        }

        /// Looks for executable mod content: a Scripts/ directory (the documented layout)
        /// or any AngelScript (.as) file anywhere in the mod tree. Directory symlinks are
        /// not followed. Any failure while walking the untrusted tree reports Unknown, so
        /// the caller refuses the mod instead of letting an exception escape LoadMod.
        ModScriptScan ScanModResources(const std::string& modPath, std::vector<std::filesystem::path>& resources)
        {
            namespace fs = std::filesystem;
            try
            {
                std::error_code ec;
                const fs::path root = FileUtils::PathFromUtf8(modPath);
                if (root.empty())
                {
                    return ModScriptScan::Unknown;
                }
                // ScanForMods accepted a plain directory, but the stored path can be swapped for
                // a link (a junction on Windows) afterwards, and the iterator below would follow
                // it out of the mods tree. An exact type match refuses symlinks and MSVC's
                // file_type::junction; the mod is then never announced with that path.
                const fs::file_status rootStatus = fs::symlink_status(root, ec);
                if (ec || rootStatus.type() != fs::file_type::directory || !IsPlainEntry(root, rootStatus.type()))
                {
                    return ModScriptScan::Unknown;
                }
                const auto canonicalRoot = fs::weakly_canonical(root, ec);
                if (ec || canonicalRoot.empty())
                {
                    return ModScriptScan::Unknown;
                }
                fs::recursive_directory_iterator it(canonicalRoot, fs::directory_options::none, ec);
                if (ec)
                {
                    return ModScriptScan::Unknown;
                }

                const fs::recursive_directory_iterator end;
                size_t inspected = 0;
                while (it != end)
                {
                    if (++inspected > kMaxModEntriesInspected)
                    {
                        return ModScriptScan::Unknown;
                    }

                    const fs::path& entryPath = it->path();
                    std::error_code typeEc;
                    const auto type = it->symlink_status(typeEc).type();
                    if (typeEc || !IsPlainEntry(entryPath, type))
                    {
                        return ModScriptScan::Unknown;
                    }
                    const bool isDirectory = type == fs::file_type::directory;
                    if (it.depth() == 0 &&
                        ((isDirectory && entryPath.filename() == "Assets") ||
                         (!isDirectory && NativeEqualsAsciiNoCase(entryPath.extension().native(), ".spk"))))
                    {
                        const auto resolved = fs::weakly_canonical(entryPath, ec);
                        if (ec || resolved.parent_path() != canonicalRoot)
                        {
                            return ModScriptScan::Unknown;
                        }
                        resources.push_back(resolved);
                    }
                    if (isDirectory && NativeEqualsAsciiNoCase(entryPath.filename().native(), "scripts"))
                    {
                        return ModScriptScan::Found;
                    }
                    if (NativeEqualsAsciiNoCase(entryPath.extension().native(), ".as"))
                    {
                        return ModScriptScan::Found;
                    }

                    it.increment(ec);
                    if (ec)
                    {
                        return ModScriptScan::Unknown;
                    }
                }
                return ModScriptScan::None;
            }
            catch (const std::exception&)
            {
                return ModScriptScan::Unknown;
            }
        }
        std::unique_ptr<SparkPakReader> OpenVerifiedModArchive(const std::filesystem::path& canonicalModRoot,
                                                               const std::filesystem::path& archivePath,
                                                               const std::string& displayPath)
        {
#ifdef _WIN32
            const HeldHandles::ScopedHandle pinnedRoot =
                HeldHandles::OpenPinnedDirectory(canonicalModRoot, /*allowReparse=*/false);
            const std::wstring rootFinal =
                pinnedRoot.IsValid() ? HeldHandles::FinalPathOf(pinnedRoot.Get()) : std::wstring();
            if (rootFinal.empty())
            {
                return nullptr;
            }
            HANDLE rawFile = ::CreateFileW(archivePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (rawFile == nullptr || rawFile == INVALID_HANDLE_VALUE)
            {
                return nullptr;
            }
            BY_HANDLE_FILE_INFORMATION info{};
            const bool validHandle =
                ::GetFileType(rawFile) == FILE_TYPE_DISK && ::GetFileInformationByHandle(rawFile, &info) &&
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
                HeldHandles::IsDirectChildPath(HeldHandles::FinalPathOf(rawFile), rootFinal);
            if (!validHandle)
            {
                ::CloseHandle(rawFile);
                return nullptr;
            }
            const int fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(rawFile), _O_RDONLY | _O_BINARY);
            if (fd < 0)
            {
                ::CloseHandle(rawFile);
                return nullptr;
            }
            FILE* stream = ::_fdopen(fd, "rb");
            if (!stream)
            {
                ::_close(fd);
                return nullptr;
            }
#else
            int openFlags = O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;
#ifdef O_NOFOLLOW
            openFlags |= O_NOFOLLOW;
#endif
            const int dirFd = ::open(canonicalModRoot.c_str(), openFlags | O_DIRECTORY);
            if (dirFd < 0)
            {
                return nullptr;
            }
            const std::string fileName = archivePath.filename().string();
            const int fd = ::openat(dirFd, fileName.c_str(), openFlags);
            ::close(dirFd);
            if (fd < 0)
            {
                return nullptr;
            }
            struct stat st
            {
            };
            if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
            {
                ::close(fd);
                return nullptr;
            }
            FILE* stream = ::fdopen(fd, "rb");
            if (!stream)
            {
                ::close(fd);
                return nullptr;
            }
#endif
            auto reader = std::make_unique<SparkPakReader>();
            if (!reader->Open(stream, displayPath))
            {
                return nullptr;
            }
            return reader;
        }
    } // namespace

    // Keep cleanup with the exact VFS used to mount, even if the global context changes.
    struct ModSystem::MountSet
    {
        VirtualFileSystem& vfs;
        std::vector<std::string> names;

        explicit MountSet(VirtualFileSystem& target) : vfs(target) {}
        ~MountSet()
        {
            for (const auto& name : names)
            {
                vfs.Unmount(name);
            }
        }
    };

    void ModSystem::SetVirtualFileSystem(VirtualFileSystem* vfs)
    {
        if (m_vfs != vfs)
        {
            m_mounts.clear();
            m_vfs = vfs;
        }
    }

    void ModSystem::Shutdown()
    {
        UnloadAll();
        m_mounts.clear();
        m_vfs = nullptr;
        m_loadCallbacks.clear();
        m_unloadCallbacks.clear();
    }

    bool ModSystem::MountModResources(const ModInfo& mod)
    {
        namespace fs = std::filesystem;
        std::vector<fs::path> resources;
        const auto result = ScanModResources(mod.path, resources);
        if (result != ModScriptScan::None)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "Refusing mod '%s': %s", mod.id.c_str(),
                            result == ModScriptScan::Found ? "script content is unsupported"
                                                           : "unsafe or unreadable directory tree");
            return false;
        }
        auto* vfs = m_vfs;
        if (!vfs)
        {
            auto* context = EngineContext::Get();
            vfs = context ? context->GetVFS() : nullptr;
        }
        if (!vfs || resources.empty())
        {
            return true;
        }

        try
        {
            constexpr int32_t basePriority = 200;
            if (mod.loadOrder > (std::numeric_limits<int32_t>::max)() - basePriority)
            {
                return false;
            }
            const int32_t priority = basePriority + mod.loadOrder;
            const std::string prefix = "mod:" + mod.id + ":";
            const fs::path modRoot = FileUtils::PathFromUtf8(mod.path);
            std::error_code rootEc;
            const fs::path canonicalModRoot = fs::weakly_canonical(modRoot, rootEc);
            if (rootEc || canonicalModRoot.empty())
            {
                return false;
            }
            std::vector<MountPoint> pending;
            std::sort(resources.begin(), resources.end());
            for (const auto& path : resources)
            {
                const auto type = fs::symlink_status(path).type();
                if (!IsPlainEntry(path, type) || fs::weakly_canonical(path) != path)
                {
                    return false;
                }
                if (path.filename() == "Assets")
                {
                    if (type != fs::file_type::directory)
                    {
                        return false;
                    }
                    pending.push_back({prefix + "assets", std::make_unique<LocalFileProvider>(path), priority});
                    continue;
                }
                const auto archive = FileUtils::TryPathToUtf8(path);
                const auto fileName = FileUtils::TryPathToUtf8(path.filename());
                if (!archive || !fileName || type != fs::file_type::regular)
                {
                    return false;
                }
                const auto mountName = prefix + "pak:" + *fileName;
                auto verifiedReader = OpenVerifiedModArchive(canonicalModRoot, path, *archive);
                if (!verifiedReader)
                {
                    return false;
                }
                auto provider = std::make_unique<ArchiveResourceProvider>(std::move(verifiedReader));
                if (!provider->IsValid())
                {
                    return false;
                }
                // Apply the same no-script policy to packed content as to loose files.
                for (const auto& entry : provider->ListFiles(""))
                {
                    const auto asset = FileUtils::PathFromUtf8(entry);
                    if (NativeEqualsAsciiNoCase(asset.extension().native(), ".as"))
                    {
                        return false;
                    }
                    for (const auto& part : asset.parent_path())
                    {
                        if (NativeEqualsAsciiNoCase(part.native(), "scripts"))
                        {
                            return false;
                        }
                    }
                }
                pending.push_back({mountName, std::move(provider), priority});
            }

            auto mounted = std::make_shared<MountSet>(*vfs);
            mounted->names.reserve(pending.size());
            for (auto& point : pending)
            {
                mounted->names.push_back(point.name);
                vfs->Mount(point.name, std::move(point.provider), point.priority);
            }
            m_mounts.emplace(mod.id, std::move(mounted));
            return true;
        }
        catch (const std::exception& error)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "Unable to mount mod '%s': %s", mod.id.c_str(), error.what());
            return false;
        }
    }

    bool ModSystem::LoadEnabledMods()
    {
        // Collect enabled mods, then order them by loadOrder (id as tiebreaker) so the
        // topological walk below is deterministic regardless of map iteration order.
        std::vector<std::string> enabled;
        std::vector<std::string> disabled;
        for (const auto& [id, info] : m_mods)
        {
            if (info.enabled)
            {
                enabled.push_back(id);
            }
            else if (info.loaded && GetModState(id) == ModState::Disabled)
            {
                disabled.push_back(id);
            }
        }
        // Apply pending disable requests before resolving new loads. A direct LoadMod
        // can be active without being enabled, so check its explicit state as well.
        for (const auto& id : disabled)
        {
            UnloadMod(id);
        }
        std::sort(enabled.begin(), enabled.end(),
                  [this](const std::string& a, const std::string& b)
                  {
                      const int orderA = m_mods[a].loadOrder;
                      const int orderB = m_mods[b].loadOrder;
                      if (orderA != orderB)
                      {
                          return orderA < orderB;
                      }
                      return a < b;
                  });

        // Topologically sort so each mod is loaded after the (enabled) dependencies it
        // declares. DFS post-order with cycle detection; loadOrder acts only as a
        // tiebreaker among mods with no ordering constraint between them.
        std::vector<std::string> ordered;
        ordered.reserve(enabled.size());
        std::unordered_map<std::string, int> visitState; // 0=unvisited, 1=in-progress, 2=done
        bool cycleDetected = false;

        std::function<void(const std::string&)> visit = [&](const std::string& id)
        {
            int& state = visitState[id];
            if (state == 2)
            {
                return;
            }
            if (state == 1)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Game,
                                "LoadEnabledMods: dependency cycle detected involving mod '%s'", id.c_str());
                cycleDetected = true;
                return;
            }
            state = 1;
            auto it = m_mods.find(id);
            if (it != m_mods.end())
            {
                for (const auto& dep : it->second.dependencies)
                {
                    // Only order against enabled dependencies; missing or disabled
                    // dependencies are reported by LoadMod's dependency check.
                    auto depIt = m_mods.find(dep);
                    if (depIt != m_mods.end() && depIt->second.enabled)
                    {
                        visit(dep);
                    }
                }
            }
            state = 2;
            ordered.push_back(id);
        };

        for (const auto& id : enabled)
        {
            visit(id);
        }

        if (cycleDetected)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game,
                            "LoadEnabledMods: aborting — dependency cycle among enabled mods");
            return false;
        }

        bool allSuccess = true;
        for (const auto& id : ordered)
        {
            if (!LoadMod(id))
            {
                allSuccess = false;
            }
        }
        return allSuccess;
    }

    void ModSystem::UnloadAll()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Unloading all mods");
        std::vector<std::string> loaded;
        for (const auto& [id, info] : m_mods)
        {
            if (info.loaded)
            {
                loaded.push_back(id);
            }
        }
        for (const auto& id : loaded)
        {
            UnloadMod(id);
        }
    }

    bool ModSystem::LoadMod(const std::string& modId)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Loading mod '%s'", modId.c_str());
        auto it = m_mods.find(modId);
        if (it == m_mods.end())
        {
            return false;
        }

        m_mounts.erase(modId);
        it->second.loaded = false;
        if (!AreDependenciesMet(modId))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "LoadMod '%s' failed — unmet dependencies", modId.c_str());
            m_modStates[modId] = ModState::Error;
            return false;
        }

        // Every declared dependency must already be loaded, not merely enabled — otherwise
        // this mod would half-initialize against a dependency that has not run yet.
        // LoadEnabledMods loads in topological order so this holds; a direct out-of-order
        // LoadMod call fails loudly here instead of silently loading against nothing.
        for (const auto& dep : it->second.dependencies)
        {
            auto depIt = m_mods.find(dep);
            if (depIt == m_mods.end() || !depIt->second.loaded)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Game, "LoadMod '%s' failed — dependency '%s' is not loaded yet",
                                modId.c_str(), dep.c_str());
                m_modStates[modId] = ModState::Error;
                return false;
            }
        }

        // The engine has no sandboxed loader for mod scripts, and mod.allowScriptMods /
        // mod.sandboxMods are not enforced by anything. A mod that ships executable
        // content must therefore never be reported Active: that status would claim its
        // scripts were vetted and running when nothing ran them.
        m_modStates[modId] = ModState::Loading;
        if (!MountModResources(it->second))
        {
            m_modStates[modId] = ModState::Error;
            return false;
        }

        // Subscribers can resolve the mod's resources from the first load callback.
        it->second.loaded = true;
        m_modStates[modId] = ModState::Active;

        for (const auto& callback : m_loadCallbacks)
        {
            SPARK_GUARDED_UPDATE("Mod:LoadCallback", "Game", { callback(modId); });
        }
        return true;
    }

    void ModSystem::DisableMod(const std::string& modId)
    {
        auto it = m_mods.find(modId);
        if (it != m_mods.end())
        {
            SPARK_LOG_INFO(Spark::LogCategory::Game, "DisableMod '%s'", modId.c_str());
            it->second.enabled = false;
            if (it->second.loaded)
            {
                UnloadMod(modId);
            }
            else
            {
                m_modStates[modId] = ModState::Disabled;
            }
        }
    }

    void ModSystem::UnloadMod(const std::string& modId)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Unloading mod '%s'", modId.c_str());
        auto it = m_mods.find(modId);
        if (it == m_mods.end())
        {
            return;
        }

        m_mounts.erase(modId);
        it->second.loaded = false;
        m_modStates[modId] = it->second.enabled ? ModState::Available : ModState::Disabled;

        for (const auto& callback : m_unloadCallbacks)
        {
            SPARK_GUARDED_UPDATE("Mod:UnloadCallback", "Game", { callback(modId); });
        }
    }

} // namespace Spark
