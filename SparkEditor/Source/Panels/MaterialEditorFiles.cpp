/**
 * @file MaterialEditorFiles.cpp
 * @brief Read and write the material editor's .spkmat assets.
 */
#include "MaterialEditorPanel.h"
#include "MaterialAuthoring.h"
#include "AssetBrowserPathUtils.h"
#include "Utils/SaveFileDurability.h"
#include "MaterialEditorMaterialParser.h"
#include "Utils/FileUtils.h"
#include "Utils/HashFNV1a.h"
#include "Utils/LogMacros.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <stdio.h> // renamex_np, RENAME_EXCL
#endif

namespace SparkEditor
{
    namespace
    {
        // First saves must publish a complete file without replacing a concurrently authored asset.
        // Stage beside the target so publication stays on one volume. Never clean up a file we failed to create.
        bool PublishNewMaterial(const std::filesystem::path& destination, std::string_view bytes)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto staging = destination.parent_path() / (".spark-material-" + std::to_string(stamp) + ".tmp");
#ifdef _WIN32
            const HANDLE file =
                ::CreateFileW(staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            DWORD written = 0;
            const bool complete =
                bytes.size() <= kMaxMaterialTextBytes &&
                ::WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                written == bytes.size();
            const bool closed = ::CloseHandle(file) != FALSE;
#else
            // C11 exclusive creation works on libc++ versions without std::ios::noreplace.
            auto* file = std::fopen(staging.c_str(), "wbx");
            if (!file)
            {
                return false;
            }
            const bool complete = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
            const bool closed = std::fclose(file) == 0;
#endif
            bool published = false;
            if (complete && closed)
            {
#ifdef _WIN32
                if (::MoveFileExW(staging.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
                {
                    return true;
                }
#else
                // Prefer an exclusive rename even on volumes without hard links. Plain rename would
                // overwrite a concurrent first save, so only fall back to another exclusive operation.
#if defined(__linux__) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
                if (::syscall(SYS_renameat2, AT_FDCWD, staging.c_str(), AT_FDCWD, destination.c_str(),
                              RENAME_NOREPLACE) == 0)
                {
                    return true;
                }
                const bool unsupported = errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
                if (::renamex_np(staging.c_str(), destination.c_str(), RENAME_EXCL) == 0)
                {
                    return true;
                }
                const bool unsupported = errno == ENOTSUP;
#else
                constexpr bool unsupported = true;
#endif
                if (unsupported)
                {
                    std::error_code linkError;
                    std::filesystem::create_hard_link(staging, destination, linkError);
                    published = !linkError;
                }
#endif
            }
            std::error_code cleanupError;
            std::filesystem::remove(staging, cleanupError);
            return published;
        }
    } // namespace

    void MaterialEditorPanel::OpenMaterial(const std::string& materialPath)
    {
        for (int index = 0; index < static_cast<int>(m_materials.size()); ++index)
        {
            if (m_materials[index].filePath == materialPath)
            {
                m_selectedMaterialIndex = index;
                m_materialError.clear();
                m_searchFilter[0] = '\0';
                SetVisible(true);
                return;
            }
        }
        const auto path = Spark::FileUtils::PathFromUtf8(materialPath);
        std::error_code error;
        constexpr uintmax_t maximumBytes = kMaxMaterialTextBytes;
        const auto size = std::filesystem::file_size(path, error);
        if (error || size > maximumBytes)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot read material '%s'",
                            materialPath.c_str());
            return;
        }
        std::ifstream file(path, std::ios::binary);
        std::string contents(static_cast<size_t>(size), '\0');
        if (!file.is_open() || !file.read(contents.data(), static_cast<std::streamsize>(contents.size())) ||
            file.peek() != std::char_traits<char>::eof() || contents.find('\0') != std::string::npos)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot read material '%s'",
                            materialPath.c_str());
            return;
        }
        MaterialDefinition material;
        material.filePath = materialPath;
        if (!ParseMaterialText(contents, material))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: invalid material '%s'", materialPath.c_str());
            return;
        }
        material.diskFingerprint = Spark::FNV1a64(std::string_view(contents));
        material.diskStamp = std::filesystem::last_write_time(path, error);
        material.projectAssetsRoot = m_textureRoot;
        m_materials.push_back(std::move(material));
        m_selectedMaterialIndex = static_cast<int>(m_materials.size()) - 1;
        m_materialError.clear();
        m_searchFilter[0] = '\0';
        SetVisible(true);
        NotifyStateChange();
    }

    bool MaterialEditorPanel::RefreshSelectedMaterial()
    {
        auto* current = GetSelectedMaterial();
        if (!current || current->isBuiltIn || current->pendingFirstSave || current->filePath.empty() ||
            current->projectAssetsRoot != m_textureRoot)
        {
            return false;
        }
        const auto path = Spark::FileUtils::PathFromUtf8(current->filePath);
        std::error_code error;
        const auto stamp = std::filesystem::last_write_time(path, error);
        if (!error && stamp == current->diskStamp)
        {
            return false;
        }
        if (current->isModified)
        {
            m_materialError = "File changed outside Spark. Duplicate your edits before reopening the file.";
            return false;
        }
        if (error || Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path) ||
            !std::filesystem::is_regular_file(path, error))
        {
            m_materialError = "Cannot read the material. Restore the file to resume updates.";
            return false;
        }
        const auto size = std::filesystem::file_size(path, error);
        if (error || size == 0 || size > kMaxMaterialTextBytes)
        {
            m_materialError = "Material is empty or too large. Keeping the last valid preview.";
            return false;
        }
        MaterialDefinition next;
        next.filePath = current->filePath;
        std::ifstream stream(path, std::ios::binary);
        std::string text(static_cast<std::size_t>(size), '\0');
        if (!stream.read(text.data(), static_cast<std::streamsize>(size)) ||
            stream.peek() != std::char_traits<char>::eof() || !ParseMaterialText(text, next) ||
            std::filesystem::last_write_time(path, error) != stamp || error)
        {
            m_materialError = "Material is invalid or still being written. Keeping the last valid preview.";
            return false;
        }
        next.diskFingerprint = Spark::FNV1a64(std::string_view(text));
        next.diskStamp = stamp;
        next.projectAssetsRoot = m_textureRoot;
        *current = std::move(next);
        m_textureHealth.clear();
        m_materialError.clear();
        NotifyStateChange();
        return true;
    }

    bool MaterialEditorPanel::CreateMaterial(const std::string& name, const std::string& shaderPath)
    {
        MaterialDefinition material;
        material.name = name;
        material.shaderPath = shaderPath;
        PopulateDefaultPBRParameters(material);
        return AddDraft(std::move(material));
    }

    bool MaterialEditorPanel::AddDraft(MaterialDefinition material)
    {
        namespace Assets = AssetBrowserDetail;
        if (const char* error = MaterialNameError(material.name))
        {
            m_materialError = error;
            return false;
        }
        const auto root = m_textureRoot.empty() ? std::filesystem::path("Assets") : Assets::PathFromUtf8(m_textureRoot);
        if (root.empty())
        {
            m_materialError = "Cannot resolve the project's Assets folder.";
            return false;
        }

        // Avoid both unsaved sibling drafts and existing files. The exclusive first save also
        // protects a file another author creates after the user has started editing.
        const std::string base = material.name;
        for (int ordinal = 1; ordinal <= 1000; ++ordinal)
        {
            if (ordinal > 1)
            {
                material.name = base + " (" + std::to_string(ordinal) + ")";
                if (MaterialNameError(material.name))
                {
                    break;
                }
            }
            const auto leaf = Assets::PathFromUtf8(material.name + ".spkmat");
            if (leaf.empty())
            {
                break;
            }
            const auto path = root / "Materials" / leaf;
            const auto target = Assets::PathToUtf8(path);
            if (target.empty())
            {
                break;
            }
            std::error_code error;
            if (std::filesystem::is_regular_file(path, error) ||
                std::any_of(m_materials.begin(), m_materials.end(), [&](const MaterialDefinition& other)
                            { return Assets::EqualAssetWord(other.filePath, target); }))
            {
                continue;
            }
            material.filePath = target;
            material.isBuiltIn = false;
            material.isModified = true;
            material.pendingFirstSave = true;
            material.projectAssetsRoot = m_textureRoot;
            m_materials.push_back(std::move(material));
            m_selectedMaterialIndex = static_cast<int>(m_materials.size()) - 1;
            m_searchFilter[0] = '\0';
            m_materialError.clear();
            SetModified(true);
            NotifyStateChange();
            return true;
        }
        m_materialError = "Choose a shorter or more distinctive material name.";
        return false;
    }

    bool MaterialEditorPanel::SaveMaterial()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Material Editor: no material selected to save");
            return false;
        }

        if (selected->isBuiltIn)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Material Editor: cannot save built-in material '%s'",
                           selected->name.c_str());
            return false;
        }

        std::string serialized;
        if (!SerializeMaterialText(*selected, serialized))
        {
            m_materialError = "Check the material name, shader and parameter values before saving.";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: material cannot round-trip safely");
            return false;
        }

        const auto materialPath = Spark::FileUtils::PathFromUtf8(selected->filePath);
        if (materialPath.empty())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot save to an empty file path");
            return false;
        }
        if (!selected->projectAssetsRoot.empty() &&
            (selected->projectAssetsRoot != m_textureRoot ||
             !AssetBrowserDetail::IsConfinedAssetPath(AssetBrowserDetail::PathFromUtf8(m_textureRoot), materialPath)))
        {
            m_materialError = "Reopen the material's project before saving.";
            return false;
        }
        if (Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(materialPath))
        {
            m_materialError = "Choose a material destination without linked folders or files.";
            return false;
        }

        std::error_code directoryError;
        if (!materialPath.parent_path().empty())
        {
            std::filesystem::create_directories(materialPath.parent_path(), directoryError);
        }
        if (directoryError)
        {
            m_materialError = "Cannot create the materials folder. " + directoryError.message();
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot create parent directory for '%s': %s",
                            selected->filePath.c_str(), directoryError.message().c_str());
            return false;
        }

        if (!selected->pendingFirstSave)
        {
            std::error_code check;
            // Some external tools preserve timestamps. Check the authored bytes as
            // well before an explicit save, even if the background poll saw no edit.
            const auto size = std::filesystem::file_size(materialPath, check);
            bool matches = !check && size <= kMaxMaterialTextBytes;
            if (matches)
            {
                std::ifstream input(materialPath, std::ios::binary);
                std::string bytes(static_cast<std::size_t>(size), '\0');
                matches = input.read(bytes.data(), static_cast<std::streamsize>(size)) &&
                          input.peek() == std::char_traits<char>::eof() && !input.bad() &&
                          Spark::FNV1a64(std::string_view(bytes)) == selected->diskFingerprint;
            }
            if (!matches || std::filesystem::last_write_time(materialPath, check) != selected->diskStamp || check)
            {
                m_materialError = "File changed outside Spark. Duplicate your edits before reopening the file.";
                return false;
            }
        }

        if (selected->pendingFirstSave)
        {
            if (!PublishNewMaterial(materialPath, serialized))
            {
                m_materialError = "Cannot create the material. Check the destination or duplicate it under a new name.";
                return false;
            }
            selected->pendingFirstSave = false;
        }
        else
        {
            std::error_code error;
            if (!Spark::SaveFileDurability::PublishFileAtomically(materialPath, serialized, error))
            {
                m_materialError = "Cannot replace the material. " + error.message();
                return false;
            }
        }

        m_materialError.clear();
        std::error_code stampError;
        selected->diskFingerprint = Spark::FNV1a64(std::string_view(serialized));
        selected->diskStamp = std::filesystem::last_write_time(materialPath, stampError);
        selected->isModified = false;
        SetModified(HasUnsavedChanges());
        std::cout << "Material Editor: saved material '" << selected->name << "' to '" << selected->filePath << "'\n";
        NotifyStateChange();
        return true;
    }

} // namespace SparkEditor
