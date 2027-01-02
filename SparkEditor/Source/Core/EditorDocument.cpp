/**
 * @file EditorDocument.cpp
 * @brief Snapshot-based undoable mutations of the edited scene document
 * @author Spark Engine Team
 * @date 2026
 */

#include "EditorDocument.h"
#include "EditorRecovery.h"
#include "../Utils/EditorFileRead.h"

#include "../CommandHistory.h"
#include "Core/Reflection.h"
#include "SceneManager/ReflectedSceneSerializer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace SparkEditor
{

    namespace
    {
        /// GameObject-menu entries that are built purely from registered
        /// component types (everything except Empty, primitives, Camera and lights).
        const std::unordered_map<std::string, std::vector<std::string>>& MenuComponentTypes()
        {
            static const std::unordered_map<std::string, std::vector<std::string>> componentMap = {
                {"Sprite", {"SpriteRenderer"}},
                {"Animated Sprite", {"SpriteRenderer", "SpriteAnimator"}},
                {"Tilemap", {"TilemapComponent"}},
                {"Camera 2D", {"Camera2D"}},
                {"Parallax Background", {"ParallaxBackground"}},
                {"Nine-Slice Sprite", {"NineSliceSprite"}},
                {"Trigger Volume", {"TriggerVolumeComponent"}},
                {"Post-Process Volume", {"PostProcessVolumeComponent"}},
                {"Fog Volume", {"FogVolumeComponent"}},
                {"Audio Reverb Zone", {"AudioReverbZoneComponent"}},
                {"Wind Zone", {"WindZoneComponent"}},
                {"Cinematic Trigger", {"CinematicTriggerComponent"}},
                {"Area Boundary", {"AreaBoundaryComponent"}},
                {"Reflection Probe", {"ReflectionProbeComponent"}},
                {"Light Probe", {"LightProbeComponent"}},
                {"Water Plane", {"WaterPlaneComponent"}},
                {"Spawn Point", {"SpawnPointComponent"}},
                {"NavMesh Obstacle", {"NavObstacleComponent"}},
                {"Occluder", {"OccluderComponent"}},
                {"Billboard", {"BillboardComponent"}},
                {"Destructible", {"DestructibleComponent"}},
                {"Dialogue Trigger", {"DialogueTriggerComponent"}},
                {"Physics Joint", {"PhysicsJointComponent"}},
                {"Character Controller", {"CharacterControllerComponent"}},
                {"Vehicle", {"VehicleComponent"}},
                {"Cover Point", {"CoverPointComponent"}},
                {"Tactical Point", {"TacticalPointComponent"}},
                {"Nav Region", {"NavRegionComponent"}},
                {"Nav Link", {"NavLinkComponent"}},
                {"Skybox", {"SkyboxComponent"}},
                {"Trail Renderer", {"TrailRendererComponent"}},
                {"Text 3D", {"Text3DComponent"}},
                {"Foliage Volume", {"FoliageVolumeComponent"}},
                {"Ragdoll", {"RagdollComponent"}},
                {"Soft Body", {"SoftBodyComponent"}},
                {"Constant Force", {"ConstantForceComponent"}},
                {"Force Region", {"ForceRegionComponent"}},
                {"Buoyancy Volume", {"BuoyancyVolumeComponent"}},
                {"Spring Arm", {"SpringArmComponent"}},
            };
            return componentMap;
        }
        bool PathContainsEmbeddedNul(const std::filesystem::path& value)
        {
            const auto& native = value.native();
            return std::find(native.begin(), native.end(), static_cast<std::filesystem::path::value_type>(0)) !=
                   native.end();
        }

        std::filesystem::path MakeDocumentTemporarySibling(const std::filesystem::path& destination)
        {
            static std::atomic<uint64_t> counter{0};
            const uint64_t nonce = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                                   counter.fetch_add(1, std::memory_order_relaxed);
            return destination.parent_path() / (destination.filename().string() + ".tmp." + std::to_string(nonce));
        }

        bool ReplaceDocumentFileAtomically(const std::filesystem::path& temporary,
                                           const std::filesystem::path& destination, std::string& error)
        {
#ifdef _WIN32
            if (::MoveFileExW(temporary.c_str(), destination.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                return true;
            }
            error = "cannot atomically replace scene file: " +
                    std::error_code(static_cast<int>(::GetLastError()), std::system_category()).message();
            return false;
#else
            std::error_code ec;
            std::filesystem::rename(temporary, destination, ec);
            if (!ec)
            {
                return true;
            }
            error = "cannot atomically replace scene file: " + ec.message();
            return false;
#endif
        }

        class ScopedTempFileCleanup
        {
          public:
            explicit ScopedTempFileCleanup(std::filesystem::path path) : m_path(std::move(path)) {}
            ~ScopedTempFileCleanup()
            {
                if (!m_committed && !m_path.empty())
                {
                    std::error_code ec;
                    std::filesystem::remove(m_path, ec);
                }
            }
            void Commit() { m_committed = true; }

          private:
            std::filesystem::path m_path;
            bool m_committed = false;
        };

        bool HasReparseOrSymlinkAtPath(const std::filesystem::path& target)
        {
            std::error_code ec;
            const auto status = std::filesystem::symlink_status(target, ec);
            if (!ec && std::filesystem::is_symlink(status))
            {
                return true;
            }
#ifdef _WIN32
            const DWORD attrs = ::GetFileAttributesW(target.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                return true;
            }
#endif
            return false;
        }

        class PinnedParentDirectory
        {
          public:
            PinnedParentDirectory() = default;
            ~PinnedParentDirectory()
            {
#ifdef _WIN32
                if (m_dirHandle != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(m_dirHandle);
                }
                if (m_rootHandle != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(m_rootHandle);
                }
#endif
            }
            PinnedParentDirectory(const PinnedParentDirectory&) = delete;
            PinnedParentDirectory& operator=(const PinnedParentDirectory&) = delete;

            bool PinAndVerify(const std::filesystem::path& parentDir, const std::filesystem::path& projectRoot,
                              std::string& error)
            {
                if (parentDir.empty())
                {
                    return true;
                }
                if (HasReparseOrSymlinkAtPath(parentDir))
                {
                    error = "parent directory is a symlink or reparse point";
                    return false;
                }
#ifdef _WIN32
                // Hold parent without FILE_SHARE_DELETE so no concurrent actor can rename,
                // delete, or swap parent (or any ancestor) for a junction during staging/replace.
                m_dirHandle =
                    ::CreateFileW(parentDir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (m_dirHandle == INVALID_HANDLE_VALUE)
                {
                    error = "cannot pin parent directory";
                    return false;
                }
                BY_HANDLE_FILE_INFORMATION dirInfo{};
                if (!::GetFileInformationByHandle(m_dirHandle, &dirInfo) ||
                    (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                    (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                {
                    error = "pinned parent directory is not a regular directory";
                    return false;
                }
                if (!projectRoot.empty())
                {
                    m_rootHandle = ::CreateFileW(projectRoot.c_str(), FILE_LIST_DIRECTORY,
                                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                    if (m_rootHandle == INVALID_HANDLE_VALUE)
                    {
                        error = "cannot pin project root directory";
                        return false;
                    }
                    BY_HANDLE_FILE_INFORMATION rootInfo{};
                    if (!::GetFileInformationByHandle(m_rootHandle, &rootInfo) ||
                        (rootInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                        (rootInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                    {
                        error = "project root is a reparse point or non-directory";
                        return false;
                    }
                    auto queryFinalPath = [](HANDLE h, std::wstring& out) -> bool
                    {
                        DWORD needed = ::GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
                        if (needed == 0)
                        {
                            return false;
                        }
                        out.resize(needed);
                        DWORD written = ::GetFinalPathNameByHandleW(h, out.data(), needed, FILE_NAME_NORMALIZED);
                        if (written == 0 || written >= needed)
                        {
                            return false;
                        }
                        out.resize(written);
                        return true;
                    };
                    std::wstring finalDir;
                    std::wstring finalRoot;
                    if (!queryFinalPath(m_dirHandle, finalDir) || !queryFinalPath(m_rootHandle, finalRoot))
                    {
                        error = "cannot verify canonical handle path containment";
                        return false;
                    }
                    const std::filesystem::path rel =
                        std::filesystem::path(finalDir).lexically_relative(std::filesystem::path(finalRoot));
                    if (rel.empty() || rel.is_absolute() || *rel.begin() == L"..")
                    {
                        error = "pinned parent directory escaped project root";
                        return false;
                    }
                }
#else
                if (!projectRoot.empty())
                {
                    std::string resolveErr;
                    std::filesystem::path check;
                    if (!ResolvePathInsideProject(projectRoot, parentDir / "__pin_probe__", check, resolveErr))
                    {
                        error = resolveErr;
                        return false;
                    }
                }
#endif
                return true;
            }

          private:
#ifdef _WIN32
            HANDLE m_dirHandle = INVALID_HANDLE_VALUE;
            HANDLE m_rootHandle = INVALID_HANDLE_VALUE;
#endif
        };

        bool WriteExclusiveRegularFile(const std::filesystem::path& temporary, std::string_view bytes,
                                       std::string& error)
        {
#ifdef _WIN32
            HANDLE h = ::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                error = "cannot create exclusive temporary scene file";
                return false;
            }
            const char* ptr = bytes.data();
            size_t remaining = bytes.size();
            while (remaining > 0)
            {
                const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1u << 20));
                DWORD written = 0;
                if (!::WriteFile(h, ptr, chunk, &written, nullptr) || written != chunk)
                {
                    ::CloseHandle(h);
                    error = "failed to write temporary scene file";
                    return false;
                }
                ptr += written;
                remaining -= written;
            }
            const BOOL flushed = ::FlushFileBuffers(h);
            ::CloseHandle(h);
            if (!flushed)
            {
                error = "failed to flush temporary scene file";
                return false;
            }
            return true;
#else
            if (HasReparseOrSymlinkAtPath(temporary) || std::filesystem::exists(temporary))
            {
                error = "temporary scene file already exists";
                return false;
            }
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output.is_open())
            {
                error = "cannot open temporary scene file for writing";
                return false;
            }
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            output.flush();
            output.close();
            if (!output.good())
            {
                error = "failed to flush temporary scene file";
                return false;
            }
            return true;
#endif
        }
    } // namespace

    void EditorDocument::SetHooks(RecordedHook onRecorded, RestoredHook onRestored)
    {
        m_onRecorded = std::move(onRecorded);
        m_onRestored = std::move(onRestored);
    }

    bool EditorDocument::IsValidEntity(::EntityID entity) const
    {
        return m_world != nullptr && entity != entt::null && m_world->GetRegistry().valid(entity);
    }

    void EditorDocument::ResetAllEntityHandles()
    {
        m_selectedEntity = entt::null;
        m_selectedEntities.clear();
        m_hoveredEntity = entt::null;
        m_activeEntity = entt::null;
        m_focusedEntity = entt::null;
    }

    void EditorDocument::ReplaceWorld(std::unique_ptr<::World> world)
    {
        m_world = std::move(world);
        ResetAllEntityHandles();
    }

    void EditorDocument::NewScene()
    {
        Spark::Editor::CommandHistory::GetInstance().Clear();
        ReplaceWorld(std::make_unique<::World>());
        m_filePath.clear();
        MarkSaved();
    }

    void EditorDocument::CloseDocument()
    {
        Spark::Editor::CommandHistory::GetInstance().Clear();
        ReplaceWorld(nullptr);
        m_filePath.clear();
        MarkSaved();
    }

    ::EntityID EditorDocument::GetSelectedEntity() const
    {
        if (IsValidEntity(m_selectedEntity))
        {
            return m_selectedEntity;
        }
        for (const auto entity : std::views::reverse(m_selectedEntities))
        {
            if (IsValidEntity(entity))
            {
                return entity;
            }
        }
        return entt::null;
    }

    void EditorDocument::SetSelectedEntity(::EntityID entity)
    {
        m_selectedEntities.clear();
        if (IsValidEntity(entity))
        {
            m_selectedEntity = entity;
            m_selectedEntities.push_back(entity);
        }
        else
        {
            m_selectedEntity = entt::null;
        }
    }

    std::vector<::EntityID> EditorDocument::GetSelectedEntities() const
    {
        std::vector<::EntityID> valid;
        valid.reserve(m_selectedEntities.size());
        std::unordered_set<uint32_t> seen;
        for (const ::EntityID id : m_selectedEntities)
        {
            if (IsValidEntity(id) && seen.insert(static_cast<uint32_t>(id)).second)
            {
                valid.push_back(id);
            }
        }
        return valid;
    }

    void EditorDocument::SetSelectedEntities(const std::vector<::EntityID>& entities)
    {
        m_selectedEntities.clear();
        std::unordered_set<uint32_t> seen;
        for (const ::EntityID id : entities)
        {
            if (IsValidEntity(id) && seen.insert(static_cast<uint32_t>(id)).second)
            {
                m_selectedEntities.push_back(id);
            }
        }
        m_selectedEntity = m_selectedEntities.empty() ? entt::null : m_selectedEntities.back();
    }

    bool EditorDocument::AddToSelection(::EntityID entity)
    {
        PruneStaleEntities();
        if (!IsValidEntity(entity))
        {
            return false;
        }
        if (std::find(m_selectedEntities.begin(), m_selectedEntities.end(), entity) != m_selectedEntities.end())
        {
            return false;
        }
        m_selectedEntities.push_back(entity);
        m_selectedEntity = entity;
        return true;
    }

    bool EditorDocument::RemoveFromSelection(::EntityID entity)
    {
        PruneStaleEntities();
        const auto erased = std::erase(m_selectedEntities, entity);
        m_selectedEntity = m_selectedEntities.empty() ? entt::null : m_selectedEntities.back();
        return erased > 0;
    }

    void EditorDocument::ClearSelection()
    {
        m_selectedEntity = entt::null;
        m_selectedEntities.clear();
    }

    bool EditorDocument::IsEntitySelected(::EntityID entity) const
    {
        if (!IsValidEntity(entity))
        {
            return false;
        }
        return std::find(m_selectedEntities.begin(), m_selectedEntities.end(), entity) != m_selectedEntities.end();
    }

    size_t EditorDocument::GetSelectionCount() const
    {
        return GetSelectedEntities().size();
    }

    ::EntityID EditorDocument::GetHoveredEntity() const
    {
        return IsValidEntity(m_hoveredEntity) ? m_hoveredEntity : entt::null;
    }

    void EditorDocument::SetHoveredEntity(::EntityID entity)
    {
        m_hoveredEntity = IsValidEntity(entity) ? entity : entt::null;
    }

    ::EntityID EditorDocument::GetActiveEntity() const
    {
        return IsValidEntity(m_activeEntity) ? m_activeEntity : entt::null;
    }

    void EditorDocument::SetActiveEntity(::EntityID entity)
    {
        m_activeEntity = IsValidEntity(entity) ? entity : entt::null;
    }

    ::EntityID EditorDocument::GetFocusedEntity() const
    {
        return IsValidEntity(m_focusedEntity) ? m_focusedEntity : entt::null;
    }

    void EditorDocument::SetFocusedEntity(::EntityID entity)
    {
        m_focusedEntity = IsValidEntity(entity) ? entity : entt::null;
    }

    size_t EditorDocument::PruneStaleEntities()
    {
        size_t pruned = 0;
        std::unordered_set<uint32_t> seen;
        std::vector<::EntityID> kept;
        kept.reserve(m_selectedEntities.size());
        for (const ::EntityID id : m_selectedEntities)
        {
            if (IsValidEntity(id) && seen.insert(static_cast<uint32_t>(id)).second)
            {
                kept.push_back(id);
            }
            else
            {
                ++pruned;
            }
        }
        m_selectedEntities = std::move(kept);

        if (m_selectedEntity != entt::null && !IsValidEntity(m_selectedEntity))
        {
            if (m_selectedEntities.empty())
            {
                ++pruned;
            }
        }
        m_selectedEntity = m_selectedEntities.empty() ? entt::null : m_selectedEntities.back();

        if (m_hoveredEntity != entt::null && !IsValidEntity(m_hoveredEntity))
        {
            m_hoveredEntity = entt::null;
            ++pruned;
        }
        if (m_activeEntity != entt::null && !IsValidEntity(m_activeEntity))
        {
            m_activeEntity = entt::null;
            ++pruned;
        }
        if (m_focusedEntity != entt::null && !IsValidEntity(m_focusedEntity))
        {
            m_focusedEntity = entt::null;
            ++pruned;
        }
        return pruned;
    }

    bool EditorDocument::IsDirty() const
    {
        return m_explicitlyDirty || Spark::Editor::CommandHistory::GetInstance().IsDirty();
    }

    void EditorDocument::MarkSaved()
    {
        m_explicitlyDirty = false;
        Spark::Editor::CommandHistory::GetInstance().MarkSaved();
    }

    bool EditorDocument::SaveToFile(const std::filesystem::path& path, std::string* error,
                                    const std::filesystem::path& projectRoot)
    {
        auto fail = [&](std::string reason)
        {
            if (error)
            {
                *error = std::move(reason);
            }
            return false;
        };

        if (error)
        {
            error->clear();
        }
        if (!m_world)
        {
            return fail("cannot save scene: document has no active World");
        }
        if (path.empty() || PathContainsEmbeddedNul(path))
        {
            return fail("cannot save scene: target path is empty or contains an embedded NUL");
        }
        if (Spark::Editor::CommandHistory::GetInstance().IsTransientSessionActive())
        {
            return fail("cannot save scene while a transient session is active");
        }
        if (Spark::Editor::CommandHistory::GetInstance().IsTransactionActive())
        {
            return fail("cannot save scene while an undo transaction is active");
        }

        std::filesystem::path destination = path;
        if (!projectRoot.empty())
        {
            std::string resolveError;
            if (!ResolvePathInsideProject(projectRoot, path, destination, resolveError))
            {
                return fail("cannot save scene outside project root: " + resolveError);
            }
        }

        if (destination.empty() || destination.filename().empty() || destination.filename() == "." ||
            destination.filename() == "..")
        {
            return fail("cannot save scene: target path does not name a file");
        }

        std::error_code fsError;
        if (std::filesystem::exists(destination, fsError))
        {
            if (fsError)
            {
                return fail("cannot inspect target scene path: " + fsError.message());
            }
            if (std::filesystem::is_directory(destination, fsError) ||
                !std::filesystem::is_regular_file(destination, fsError))
            {
                return fail("cannot save scene: target path is a directory or non-regular file");
            }
        }
        else if (fsError)
        {
            return fail("cannot inspect target scene path: " + fsError.message());
        }

        const std::filesystem::path parent = destination.parent_path();
        if (!parent.empty())
        {
            fsError.clear();
            if (std::filesystem::exists(parent, fsError) && !std::filesystem::is_directory(parent, fsError))
            {
                return fail("cannot save scene: parent path is not a directory");
            }
            fsError.clear();
            if (!std::filesystem::exists(parent, fsError))
            {
                fsError.clear();
                std::filesystem::create_directories(parent, fsError);
                if (fsError)
                {
                    return fail("cannot create parent directory for scene: " + fsError.message());
                }
            }
        }

        // Validate and serialize in memory BEFORE opening or touching any file on disk,
        // so serialization failures can never create partial files or clobber existing data.
        std::string serialized;
        std::string serializeError;
        if (!Spark::TrySerializeWorld(*m_world, serialized, &serializeError))
        {
            return fail("cannot serialize scene: " + serializeError);
        }

        PinnedParentDirectory pinnedParent;
        std::string pinError;
        if (!pinnedParent.PinAndVerify(parent, projectRoot, pinError))
        {
            return fail("cannot save scene: " + pinError);
        }
        if (HasReparseOrSymlinkAtPath(destination))
        {
            return fail("cannot save scene: target path is a symlink or reparse point");
        }

        const std::filesystem::path temporary = MakeDocumentTemporarySibling(destination);
        ScopedTempFileCleanup tempCleanup(temporary);

        std::string writeError;
        if (!WriteExclusiveRegularFile(temporary, serialized, writeError))
        {
            return fail(writeError);
        }

        std::string reread;
        if (ReadRegularFileBounded(temporary, Spark::kMaxSceneDocumentBytes, reread) != BoundedReadStatus::Ok ||
            reread != serialized)
        {
            return fail("temporary scene file verification failed");
        }

        if (HasReparseOrSymlinkAtPath(destination))
        {
            return fail("cannot save scene: target path became a symlink or reparse point");
        }

        std::string replaceError;
        if (!ReplaceDocumentFileAtomically(temporary, destination, replaceError))
        {
            return fail(replaceError);
        }

        tempCleanup.Commit();
        m_filePath = destination;
        MarkSaved();
        return true;
    }

    bool EditorDocument::LoadFromFile(const std::filesystem::path& path, std::string* error,
                                      const std::filesystem::path& projectRoot)
    {
        auto fail = [&](std::string reason)
        {
            if (error)
            {
                *error = std::move(reason);
            }
            return false;
        };

        if (error)
        {
            error->clear();
        }
        if (path.empty() || PathContainsEmbeddedNul(path))
        {
            return fail("cannot load scene: path is empty or contains an embedded NUL");
        }

        std::filesystem::path resolved = path;
        if (!projectRoot.empty())
        {
            std::string resolveError;
            if (!ResolvePathInsideProject(projectRoot, path, resolved, resolveError))
            {
                return fail("cannot load scene outside project root: " + resolveError);
            }
        }

        std::error_code fsError;
        if (!std::filesystem::exists(resolved, fsError) || fsError ||
            !std::filesystem::is_regular_file(resolved, fsError) || fsError)
        {
            return fail("cannot load scene: file does not exist or is not a regular file");
        }

        auto fresh = std::make_unique<::World>();
        std::string loadError;
        if (!Spark::LoadWorld(*fresh, resolved.string(), &loadError))
        {
            return fail("cannot load scene: " + loadError);
        }

        Spark::Editor::CommandHistory::GetInstance().Clear();
        ReplaceWorld(std::move(fresh));
        m_filePath = resolved;
        MarkSaved();
        return true;
    }

    std::string EditorDocument::Capture() const
    {
        return m_world ? Spark::SerializeWorld(*m_world) : std::string{};
    }

    bool EditorDocument::Restore(const std::string& json, ::EntityID selection)
    {
        if (!m_world)
        {
            return false;
        }
        auto restored = std::make_unique<::World>();
        // Undo/redo and play-mode snapshots are SerializeWorld output captured in this process.
        if (!Spark::DeserializeInto(*restored, json, Spark::SceneDeserializeMode::TrustedSnapshot))
        {
            return false;
        }

        // Keep the World object's address: panels and commands hold it.
        m_world->GetRegistry() = std::move(restored->GetRegistry());
        ResetAllEntityHandles();
        if (m_onRestored)
        {
            m_onRestored();
        }
        if (selection != entt::null && m_world->GetRegistry().valid(selection))
        {
            SetSelectedEntity(selection);
        }
        return true;
    }

    bool EditorDocument::CreateEntity(const std::string& menuName)
    {
        if (!m_world)
        {
            return false;
        }

        const std::string before = Spark::SerializeWorld(*m_world);
        const ::EntityID selectionBefore = GetSelectedEntity();

        std::string entityName = menuName == "Empty" ? "Entity" : menuName;
        if (menuName == "FPS Spawn Point")
        {
            // Reflected gameplay scenes require unique names, including across component types.
            std::unordered_set<std::string> names;
            for (const auto id : m_world->GetEntitiesWith<::NameComponent>())
            {
                names.insert(m_world->GetComponent<::NameComponent>(id)->name);
            }
            for (size_t suffix = 2; names.contains(entityName); ++suffix)
            {
                entityName = menuName + " " + std::to_string(suffix);
            }
        }
        const ::EntityID entity = m_world->CreateEntity(entityName);
        m_world->AddComponent<::Transform>(entity);

        auto failUnsupported = [&]()
        {
            m_world->DestroyEntity(entity);
            return false;
        };

        if (menuName == "Cube" || menuName == "Sphere" || menuName == "Cylinder" || menuName == "Plane")
        {
            auto& mesh = m_world->AddComponent<::MeshRenderer>(entity);
            mesh.meshPath = "__spark_primitive_" + menuName + ".obj";
        }
        else if (menuName == "FPS Spawn Point")
        {
            // The FPS adapter uses exact positions. The player's death timer is separate.
            auto& spawn = m_world->AddComponent<::SpawnPointComponent>(entity);
            spawn.spawnRadius = 0.0f;
            spawn.respawnDelay = 0.0f;
        }
        else if (menuName == "Camera")
        {
            auto& camera = m_world->AddComponent<::Camera>(entity);
            bool hasMainCamera = false;
            for (const ::EntityID other : m_world->GetEntitiesWith<::Camera>())
            {
                if (other != entity && m_world->GetComponent<::Camera>(other)->isMainCamera)
                {
                    hasMainCamera = true;
                    break;
                }
            }
            camera.isMainCamera = !hasMainCamera;
        }
        else if (menuName == "Directional Light" || menuName == "Point Light" || menuName == "Spot Light")
        {
            auto& light = m_world->AddComponent<::LightComponent>(entity);
            light.type = menuName == "Directional Light" ? ::LightComponent::Type::Directional
                         : menuName == "Spot Light"      ? ::LightComponent::Type::Spot
                                                         : ::LightComponent::Type::Point;
        }
        else if (menuName != "Empty")
        {
            const auto& componentMap = MenuComponentTypes();
            const auto it = componentMap.find(menuName);
            if (it == componentMap.end())
            {
                return failUnsupported();
            }
            auto& factory = Spark::ComponentFactory::Get();
            for (const std::string& type : it->second)
            {
                if (!factory.IsRegistered(type))
                {
                    return failUnsupported();
                }
                factory.AddComponent(type, m_world.get(), static_cast<uint32_t>(entity));
            }
        }

        const std::string after = Spark::SerializeWorld(*m_world);
        const std::string description = "Create " + (menuName == "Empty" ? std::string("Entity") : menuName);
        return CommitSnapshot(before, after, entity, selectionBefore, description);
    }

    bool EditorDocument::DeleteSelected()
    {
        PruneStaleEntities();
        if (!m_world || m_selectedEntity == entt::null)
        {
            return false;
        }
        const std::string before = Spark::SerializeWorld(*m_world);
        const ::EntityID selectionBefore = m_selectedEntity;
        m_world->DestroyEntity(m_selectedEntity);
        PruneStaleEntities();
        ClearSelection();
        const std::string after = Spark::SerializeWorld(*m_world);
        return CommitSnapshot(before, after, entt::null, selectionBefore, "Delete Entity");
    }

    bool EditorDocument::RecordCreated(const std::string& before, ::EntityID created, const std::string& description)
    {
        if (!m_world || before.empty() || !m_world->GetRegistry().valid(created))
        {
            return false;
        }
        const auto after = Capture();
        if (after.empty() || after == before)
        {
            return false;
        }
        return CommitSnapshot(before, after, created, GetSelectedEntity(), description);
    }

    bool EditorDocument::RecordApplied(const std::string& before, const std::string& description)
    {
        if (!m_world || before.empty())
        {
            return false;
        }
        PruneStaleEntities();
        const std::string after = Spark::SerializeWorld(*m_world);
        if (after == before)
        {
            return false;
        }
        const ::EntityID currentSelection = GetSelectedEntity();
        return CommitSnapshot(before, after, currentSelection, currentSelection, description);
    }

    bool EditorDocument::CommitSnapshot(const std::string& before, const std::string& after, ::EntityID redoSelection,
                                        ::EntityID undoSelection, const std::string& description)
    {
        // Execute runs the redo body immediately, so the live World is the
        // restored `after` snapshot from here on: exactly what a later redo reproduces.
        // Init-captures hold non-const strings, so moving a lambda moves its snapshot
        // instead of copying it (a plain capture of a const& would be a const member).
        Spark::Editor::CommandHistory::GetInstance().Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [this, snapshot = after, redoSelection]() { Restore(snapshot, redoSelection); },
            [this, snapshot = before, undoSelection]() { Restore(snapshot, undoSelection); }, description));
        if (m_onRecorded)
        {
            m_onRecorded(description);
        }
        return true;
    }

} // namespace SparkEditor
