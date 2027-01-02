#include "SceneManager/ReflectedSceneSerializer.h"

#include "Core/PlayScene.h"
#include "Core/Reflection.h"
#include "Engine/ECS/Components.h"
#include "Utils/LogMacros.h"
#include "Utils/SaveFileDurability.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <filesystem>
#include <new>
#include <string>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace Spark
{
    namespace
    {
        /// Read a scene document of at most kMaxSceneDocumentBytes. The size is
        /// checked before anything is allocated, and the read itself stops one byte
        /// past the limit, so a file that grows between the size check and the read
        /// is rejected too. On failure @p reason names the cause.
        bool ReadTextFile(const std::filesystem::path& path, std::string& text, std::string& reason)
        {
            text.clear();
            if (SaveFileDurability::HasUnsafePathComponents(path, /*rejectTraversalSegments=*/true) ||
                SaveFileDurability::PathContainsLinkOrReparseEscape(path))
            {
                reason = "file path is unsafe or traverses a link";
                return false;
            }
            std::error_code statusError;
            if (std::filesystem::symlink_status(path, statusError).type() != std::filesystem::file_type::regular ||
                statusError)
            {
                reason = "file is not a regular file";
                return false;
            }
            const std::uintmax_t declaredSize = std::filesystem::file_size(path, statusError);
            if (statusError)
            {
                reason = "file size could not be read: " + statusError.message();
                return false;
            }
            if (declaredSize > kMaxSceneDocumentBytes)
            {
                reason = std::format("file is {} bytes; the scene size limit is {} bytes", declaredSize,
                                     kMaxSceneDocumentBytes);
                return false;
            }

            std::ifstream input(path, std::ios::binary);
            if (!input.is_open())
            {
                reason = "file could not be read";
                return false;
            }
            try
            {
                text.reserve(static_cast<size_t>(declaredSize));
                constexpr size_t kChunkBytes = size_t{1024} * 1024u;
                std::string chunk(kChunkBytes, '\0');
                while (input)
                {
                    input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                    const auto got = static_cast<size_t>(input.gcount());
                    if (got == 0)
                        break;
                    if (static_cast<uint64_t>(text.size()) + got > kMaxSceneDocumentBytes)
                    {
                        text.clear();
                        reason = std::format("file grew past the scene size limit of {} bytes while being read",
                                             kMaxSceneDocumentBytes);
                        return false;
                    }
                    text.append(chunk.data(), got);
                }
            }
            catch (const std::bad_alloc&)
            {
                text.clear();
                reason = "not enough memory to read the file";
                return false;
            }
            if (input.bad())
            {
                text.clear();
                reason = "file could not be read";
                return false;
            }
            return true;
        }

        void RemoveFileNoThrow(const std::filesystem::path& path)
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }

        bool IsConfinedUtf8ScenePath(const std::string& rawPath, std::filesystem::path& outNative, std::string& reason)
        {
            if (rawPath.empty() || SaveFileDurability::HasControlOrNullChars(rawPath))
            {
                reason = "scene path is empty or contains control characters";
                return false;
            }
            try
            {
                outNative = std::filesystem::u8path(rawPath);
                if (SaveFileDurability::HasUnsafePathComponents(outNative, /*rejectTraversalSegments=*/true))
                {
                    reason = "scene path contains unsafe or reserved components";
                    return false;
                }
                if (SaveFileDurability::PathContainsLinkOrReparseEscape(outNative))
                {
                    reason = "scene path traverses a symlink or reparse point";
                    return false;
                }
                return true;
            }
            catch (const std::exception& ex)
            {
                reason = ex.what();
                return false;
            }
        }
    } // namespace

    bool ReflectedSceneDetail::ReadPlaySceneSnapshot(::World& staging, const std::filesystem::path& path,
                                                     std::string& reason)
    {
        std::string text;
        return ReadTextFile(path, text, reason) &&
               DeserializeInto(staging, text, SceneDeserializeMode::StrictRecovery, &reason);
    }

    bool SaveWorld(const World& world, const std::string& path, std::string* error)
    {
        if (error)
        {
            error->clear();
        }

        std::filesystem::path destination;
        std::string pathReason;
        if (!IsConfinedUtf8ScenePath(path, destination, pathReason))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "[ReflectedScene] refusing unsafe path %s: %s", path.c_str(),
                            pathReason.c_str());
            if (error)
            {
                *error = "Scene '" + path + "' was not saved: " + pathReason + ".";
            }
            return false;
        }

        std::filesystem::path backup = destination;
        backup += ".bak";
        if (SaveFileDurability::IsLinkOrReparsePoint(backup))
        {
            if (error)
            {
                *error = "Scene '" + path + "' was not saved: backup path is a link or reparse point.";
            }
            return false;
        }

        // Serialize before touching any file. A world the reader would refuse (a
        // NaN/Inf field, or a document over the size or value caps) must fail here:
        // writing it would make LoadWorld reject the new primary and silently fall
        // back to the older .bak, discarding everything since that save.
        std::string serialized;
        std::string serializeReason;
        if (!TrySerializeWorld(world, serialized, &serializeReason))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "[ReflectedScene] refusing to save %s: %s", path.c_str(),
                            serializeReason.c_str());
            if (error)
            {
                *error = "Scene '" + path + "' was not saved: " + serializeReason + ".";
            }
            return false;
        }

        std::filesystem::path temporary = destination;
        temporary += ".tmp";
        std::filesystem::path backupTemporary = backup;
        backupTemporary += ".tmp";

        const auto fail = [&](const char* stage, const std::error_code& ioError)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "[ReflectedScene] %s failed for %s: %s", stage, path.c_str(),
                           ioError.message().c_str());
            if (error)
            {
                *error = "Scene '" + path + "' was not saved: " + stage + " failed: " + ioError.message() + ".";
            }
            return false;
        };

        std::error_code ioError;
        if (!SaveFileDurability::WriteStagingFile(temporary, serialized, ioError))
        {
            RemoveFileNoThrow(temporary);
            return fail("durable staging write", ioError);
        }

        // Preserve the previous image only when it is a loadable scene. A
        // corrupt destination must never displace the last known-good backup.
        // A destination over the size limit is not loadable, so it is treated like
        // any other invalid previous image: never read whole, never kept as .bak.
        std::string previous;
        std::string previousReason;
        if (ReadTextFile(destination, previous, previousReason))
        {
            World validationWorld(World::EntityEventCleanupMode::Suppressed);
            if (DeserializeInto(validationWorld, previous))
            {
                if (!SaveFileDurability::WriteStagingFile(backupTemporary, previous, ioError) ||
                    SaveFileDurability::ReplaceFileAtomically(backupTemporary, backup, ioError) ==
                        SaveFileDurability::ReplaceOutcome::NotCommitted)
                {
                    RemoveFileNoThrow(temporary);
                    RemoveFileNoThrow(backupTemporary);
                    return fail("previous-good backup", ioError);
                }
            }
        }

        if (SaveFileDurability::ReplaceFileAtomically(temporary, destination, ioError) ==
            SaveFileDurability::ReplaceOutcome::NotCommitted)
        {
            RemoveFileNoThrow(temporary);
            return fail("atomic replace", ioError);
        }
        return true;
    }

    bool LoadWorld(World& world, const std::string& path, std::string* error)
    {
        if (error)
        {
            error->clear();
        }

        std::filesystem::path primary;
        std::string pathReason;
        if (!IsConfinedUtf8ScenePath(path, primary, pathReason))
        {
            if (error)
            {
                *error = "Scene '" + path + "' was rejected: " + pathReason + ".";
            }
            return false;
        }
        std::filesystem::path backup = primary;
        backup += ".bak";

        const auto loadCandidate = [&](const std::filesystem::path& candidatePath, std::string& reason) -> bool
        {
            if (SaveFileDurability::PathContainsLinkOrReparseEscape(candidatePath))
            {
                reason = "file is a link or traverses a link";
                return false;
            }
            std::error_code existsError;
            const auto candidateStatus = std::filesystem::symlink_status(candidatePath, existsError);
            if (existsError || candidateStatus.type() == std::filesystem::file_type::not_found)
            {
                reason = "file does not exist";
                return false;
            }

            std::string text;
            if (!ReadTextFile(candidatePath, text, reason))
            {
                return false;
            }

            // Deserialize into an isolated world first. A malformed document
            // can fail after creating entities or components; applying that
            // attempt directly to the caller would contaminate a later backup
            // recovery (and could leave a live editor document partially read).
            World staged;
            if (!DeserializeInto(staged, text, SceneDeserializeMode::Permissive, &reason))
                return false;

            // The editor and runtime replace the loaded document. Install only
            // a candidate that completed successfully, so a failed primary or
            // backup leaves the caller's existing world untouched.
            world.GetRegistry() = std::move(staged.GetRegistry());
            return true;
        };

        std::string primaryReason;
        if (loadCandidate(primary, primaryReason))
            return true;

        std::string backupReason;
        if (!loadCandidate(backup, backupReason))
        {
            if (error)
            {
                *error = "Scene '" + path + "' was rejected: " + primaryReason + ". Previous-good backup '" + path +
                         ".bak' was not usable: " + backupReason + ".";
            }
            return false;
        }

        SPARK_LOG_WARN(Spark::LogCategory::Core, "[ReflectedScene] recovering %s from previous-good backup (%s)",
                       path.c_str(), primaryReason.c_str());
        return true;
    }
} // namespace Spark
