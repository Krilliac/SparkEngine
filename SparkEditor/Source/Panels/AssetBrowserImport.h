/// @file AssetBrowserImport.h
/// Stateless file and material decisions for the Asset Browser. Called on import or selection,
/// never as part of drawing each grid cell. Paths and the resulting draft own their storage.
#pragma once

#include "AssetBrowserPathUtils.h"
#include <array>
#include <sstream>
#include <vector>

namespace SparkEditor::AssetBrowserDetail
{
    /// File drops are a data-only operation. Sidecars belong to the local processing pipeline.
    [[nodiscard]] inline bool CanDropAsset(std::string_view extension)
    {
        const auto kind = ClassifyAssetKind(extension);
        return (kind != AssetKind::Other && kind != AssetKind::Script) || EqualAssetWord(extension, ".json") ||
               EqualAssetWord(extension, ".mtl") || EqualAssetWord(extension, ".bin");
    }

    /// Also reserve names with orphaned metadata. The eventual exclusive create handles races.
    [[nodiscard]] inline fs::path NewAssetPath(const fs::path& directory, const fs::path& leaf)
    {
        const std::string name = PathToUtf8(leaf);
        if (leaf.has_parent_path() || !SafeRelativeAssetPath(name) || name.find_first_of("\\\"<>|?*") != name.npos)
        {
            return {};
        }
        const auto stem = PathToUtf8(leaf.stem());
        const auto ext = PathToUtf8(leaf.extension());
        for (int i = 0; i < 10000; ++i)
        {
            auto path =
                directory /
                (i == 0 ? leaf : PathFromUtf8(std::string(stem).append("_").append(std::to_string(i)).append(ext)));
            auto sidecar = path;
            sidecar += ".meta";
            // symlink_status treats a dangling link as occupied too.
            std::error_code ec;
            const auto file = fs::symlink_status(path, ec);
            if (ec && ec != std::errc::no_such_file_or_directory)
            {
                return {};
            }
            if (file.type() == fs::file_type::not_found &&
                fs::symlink_status(sidecar, ec).type() == fs::file_type::not_found)
            {
                return path;
            }
            if (ec && ec != std::errc::no_such_file_or_directory)
            {
                return {};
            }
        }
        return {};
    }

    struct MaterialDraft
    {
        std::string stem;
        std::string albedo;
        std::string normal;
        std::string roughness;
        std::string problem;

        [[nodiscard]] bool Ready() const { return !albedo.empty() && problem.empty(); }

        /// The basic renderer reads these three map keys and project-relative forward-slash paths.
        [[nodiscard]] std::string Json() const
        {
            if (!Ready())
            {
                return {};
            }
            std::ostringstream json;
            json << "{\n  \"shader\": \"PBR\",\n  \"albedo\": \"" << albedo << "\"";
            if (!normal.empty())
            {
                json << ",\n  \"normal\": \"" << normal << "\"";
            }
            if (!roughness.empty())
            {
                json << ",\n  \"roughness\": \"" << roughness << "\"";
            }
            json << ",\n  \"tiling\": [1, 1]\n}\n";
            return json.str();
        }
    };

    /// A selection owns only thumbnail samples or projected triangle corners, never source data or GPU state.
    struct SelectionPreview
    {
        std::string path;
        std::string description;
        std::uintmax_t bytes = 0;
        MaterialDraft material;
        int width = 0;
        int height = 0;
        std::vector<std::array<unsigned char, 4>> pixels;
        std::vector<std::array<float, 2>> projected;
    };

    /// Match only the slots consumed by BasicMaterial. An untagged color image can be the albedo.
    inline std::string* MatchTextureSlot(MaterialDraft& draft, std::string& stem)
    {
        // Preserve the exclusive copy suffix across a repeated drop. Rock_normal_1.png
        // belongs to Rock_1.obj and must not become a color image called Rock_normal_1.
        auto roleEnd = stem.size();
        const auto copySuffix = stem.find_last_of('_');
        if (copySuffix != std::string::npos && copySuffix > 0 && copySuffix + 1 < stem.size() &&
            stem.find_first_not_of("0123456789", copySuffix + 1) == std::string::npos)
        {
            roleEnd = copySuffix;
        }
        const auto roleStem = std::string_view(stem).substr(0, roleEnd);
        const auto separator = roleStem.find_last_of("_-.");
        if (separator == std::string::npos || separator == 0)
        {
            return &draft.albedo;
        }
        const auto suffix = roleStem.substr(separator + 1);
        const auto is = [suffix](std::string_view label) { return EqualAssetWord(suffix, label); };
        std::string* slot = &draft.albedo;
        if (is("normal") || is("nrm") || is("n"))
        {
            slot = &draft.normal;
        }
        else if (is("roughness") || is("rough"))
        {
            slot = &draft.roughness;
        }
        else if (is("metallic") || is("metalness") || is("ao") || is("emission") || is("emissive") || is("orm") ||
                 is("height") || is("mask") || is("opacity") || is("displacement") || is("specular"))
        {
            return nullptr;
        }
        else if (!is("albedo") && !is("basecolor") && !is("diffuse") && !is("color"))
        {
            return slot;
        }
        stem.erase(separator, roleEnd - separator);
        return slot;
    }

    // Do not bind a copied mesh to an older texture or external glTF buffer.
    inline bool CompatibleDropNames(const fs::path& directory, const std::vector<std::string>& paths)
    {
        if (paths.size() < 2)
        {
            return true;
        }
        std::vector<std::pair<std::string, std::string>> groups;
        std::vector<std::string> names;
        bool linked = false, renamed = false;
        for (const auto& raw : paths)
        {
            const auto file = PathFromUtf8(raw);
            const auto extension = PathToUtf8(file.extension());
            if (!CanDropAsset(extension))
            {
                continue;
            }
            const auto target = NewAssetPath(directory, file.filename());
            if (target.empty())
            {
                return false;
            }
            const auto name = PathToUtf8(file.filename());
            linked |= EqualAssetWord(extension, ".gltf") || EqualAssetWord(extension, ".glb") ||
                      EqualAssetWord(extension, ".mtl") || EqualAssetWord(extension, ".bin") ||
                      EqualAssetWord(extension, ".json") || EqualAssetWord(extension, ".spkmat");
            renamed |= target.filename() != file.filename();
            for (const auto& previous : names)
            {
                renamed |= EqualAssetWord(previous, name);
            }
            names.push_back(name);
            const auto kind = ClassifyAssetKind(extension);
            if (kind != AssetKind::Mesh && kind != AssetKind::Texture)
            {
                continue;
            }
            auto group = PathToUtf8(file.stem());
            auto result = PathToUtf8(target.stem());
            MaterialDraft unused;
            if (kind == AssetKind::Texture && (!MatchTextureSlot(unused, group) || !MatchTextureSlot(unused, result)))
            {
                continue;
            }
            for (const auto& [source, destination] : groups)
            {
                if (EqualAssetWord(source, group) != EqualAssetWord(destination, result))
                {
                    return false;
                }
            }
            groups.emplace_back(group, result);
        }
        return !(linked && renamed);
    }

    /// Build a draft only from same-folder, unambiguous, portable references. Never follow a map
    /// link or try to read neighboring source files outside the project's existing asset list.
    inline MaterialDraft MatchMaterial(const fs::path& root, const fs::path& selected,
                                       const std::vector<std::string>& files)
    {
        MaterialDraft draft;
        const auto kind = ClassifyAssetKind(PathToUtf8(selected.extension()));
        draft.stem = PathToUtf8(selected.stem());
        if (kind != AssetKind::Mesh && (kind != AssetKind::Texture || !MatchTextureSlot(draft, draft.stem)))
        {
            draft.problem = "Select a mesh, color, normal or roughness map";
            return draft;
        }
        for (const auto& file : files)
        {
            const auto path = PathFromUtf8(file);
            if (path.parent_path() != selected.parent_path() ||
                ClassifyAssetKind(PathToUtf8(path.extension())) != AssetKind::Texture)
            {
                continue;
            }
            auto base = PathToUtf8(path.stem());
            auto* slot = MatchTextureSlot(draft, base);
            if (!slot || !EqualAssetWord(base, draft.stem))
            {
                continue;
            }
            if (!slot->empty())
            {
                draft.problem = "Multiple images match one material slot. Rename the extra map first.";
                return draft;
            }
            const auto relative = PathToUtf8(path.lexically_relative(root));
            std::error_code ec;
            // The renderer uses a minimal JSON reader which does not unescape quotes in paths.
            if (!SafeRelativeAssetPath(relative) || relative.find_first_of("\\\"") != relative.npos ||
                !IsConfinedAssetPath(root, path) || !fs::is_regular_file(fs::symlink_status(path, ec)) || ec ||
                fs::file_size(path, ec) == 0 || ec)
            {
                draft.problem = "Check the texture path and file size";
                return draft;
            }
            *slot = "Assets/" + relative;
        }
        if (draft.albedo.empty())
        {
            draft.problem = "Add a matching _albedo image in this folder";
        }
        return draft;
    }
} // namespace SparkEditor::AssetBrowserDetail
