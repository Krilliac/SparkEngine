/**
 * @file InspectorWorldAssetDrop.cpp
 * @brief Asset drag/drop onto World-backed Inspector fields (EDT-210).
 */

#include <cstdint>
#include "InspectorWorldAssetDrop.h"

#include "AssetBrowserPathUtils.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Graphics/ProjectAssetPath.h"

#include <array>
#include <unordered_map>

namespace SparkEditor
{
    namespace
    {
        // Alias the global ECS type: `std::string ::MeshRenderer::*` would be
        // parsed as the nested-name `std::string::MeshRenderer`.
        using EcsMeshRenderer = ::MeshRenderer;

        /// One reflected field that accepts an asset drop.
        struct WorldAssetField
        {
            std::string_view component;
            std::string_view field;
            EditorAssetKind kind;
            std::string EcsMeshRenderer::*member;
            const char* undoLabel;
        };

        constexpr std::array<WorldAssetField, 2> kWorldAssetFields = {{
            {"MeshRenderer", "meshPath", EditorAssetKind::Mesh, &::MeshRenderer::meshPath, "Assign Mesh Asset"},
            {"MeshRenderer", "materialPath", EditorAssetKind::Material, &::MeshRenderer::materialPath,
             "Assign Material Asset"},
        }};

        const WorldAssetField* FindWorldAssetField(std::string_view componentType, std::string_view fieldName)
        {
            for (const WorldAssetField& entry : kWorldAssetFields)
            {
                if (entry.component == componentType && entry.field == fieldName)
                {
                    return &entry;
                }
            }
            return nullptr;
        }

        namespace fs = std::filesystem;
        enum class AssetFile : std::uint8_t
        {
            Unchecked,
            Missing,
            Present
        };

        fs::path ActiveRoot(const fs::path& projectRoot)
        {
            std::error_code error;
            if (!projectRoot.is_absolute() || !fs::is_directory(projectRoot, error))
            {
                return {};
            }
            auto root = fs::canonical(projectRoot, error);
            return error ? fs::path{} : root;
        }

        AssetFile InspectReference(const fs::path& root, std::string_view reference, EditorAssetKind kind)
        {
            if (!IsValidEditorAssetReference(reference, kind) || !AssetBrowserDetail::SafeRelativeAssetPath(reference))
            {
                return AssetFile::Unchecked;
            }
            const auto resolved = Spark::ResolveProjectAssetPath(AssetBrowserDetail::PathToUtf8(root), reference);
            if (!resolved)
            {
                return AssetFile::Unchecked;
            }
            // The renderer confines paths to the project. A browser replacement must additionally
            // remain under Assets/ with a compatible extension after resolving directory and file links.
            const auto relative = AssetBrowserDetail::PathToUtf8(resolved->nativePath.lexically_relative(root));
            if (!IsValidEditorAssetReference(relative, kind) || !AssetBrowserDetail::SafeRelativeAssetPath(relative))
            {
                return AssetFile::Unchecked;
            }

            std::error_code error;
            const auto status = fs::status(resolved->nativePath, error);
            if (status.type() == fs::file_type::not_found)
            {
                return AssetFile::Missing;
            }
            return !error && fs::is_regular_file(status) ? AssetFile::Present : AssetFile::Unchecked;
        }
    } // namespace

    std::optional<EditorAssetKind> AssetKindForField(std::string_view componentType, std::string_view fieldName)
    {
        if (const WorldAssetField* entry = FindWorldAssetField(componentType, fieldName))
        {
            return entry->kind;
        }
        return std::nullopt;
    }

    AssetDropResult ApplyWorldAssetDrop(::World& world, ::EntityID entity, std::string_view componentType,
                                        std::string_view fieldName, const std::string& reference,
                                        const std::function<std::string()>& snapshot,
                                        const InspectorPendingWorldEdit::CommitFn& commit)
    {
        const WorldAssetField* entry = FindWorldAssetField(componentType, fieldName);
        if (entry == nullptr || !IsValidEditorAssetReference(reference, entry->kind))
        {
            return AssetDropResult::Rejected;
        }

        entt::registry& registry = world.GetRegistry();
        if (entity == entt::null || !registry.valid(entity))
        {
            return AssetDropResult::NoComponent;
        }
        auto* renderer = registry.try_get<::MeshRenderer>(entity);
        if (renderer == nullptr)
        {
            return AssetDropResult::NoComponent;
        }

        std::string& slot = renderer->*(entry->member);
        if (slot == reference)
        {
            return AssetDropResult::Unchanged;
        }

        const std::string before = snapshot ? snapshot() : std::string{};
        if (before.empty() || !commit)
        {
            return AssetDropResult::Rejected;
        }

        std::string previous = slot;
        const bool previousDirty = renderer->worldMatrixDirty;
        slot = reference;
        renderer->worldMatrixDirty = true;
        if (commit(before, entry->undoLabel))
        {
            return AssetDropResult::Applied;
        }

        // Nothing was recorded, so the registry was not replaced and the
        // component pointer is still live: undo the write in place.
        slot = std::move(previous);
        renderer->worldMatrixDirty = previousDirty;
        return AssetDropResult::Rejected;
    }

    std::vector<MissingWorldAsset> FindMissingWorldAssets(::World& world, const std::filesystem::path& projectRoot,
                                                          bool* complete)
    {
        const auto root = ActiveRoot(projectRoot);
        if (complete)
        {
            *complete = !root.empty();
        }
        if (root.empty())
        {
            return {};
        }

        std::vector<MissingWorldAsset> missing;
        // Keys borrow live component strings only during this read-only traversal.
        std::unordered_map<std::string_view, AssetFile> checked;
        const auto view = world.GetEntitiesWith<EcsMeshRenderer>();
        for (const auto [entity, renderer] : view.each())
        {
            for (const auto& entry : kWorldAssetFields)
            {
                const auto& reference = renderer.*(entry.member);
                if (!reference.starts_with("Assets/"))
                {
                    continue;
                }
                if (!IsValidEditorAssetReference(reference, entry.kind))
                {
                    if (complete)
                    {
                        *complete = false;
                    }
                    continue;
                }
                auto [it, inserted] = checked.try_emplace(reference);
                if (inserted)
                {
                    it->second = InspectReference(root, reference, entry.kind);
                }
                if (it->second == AssetFile::Missing)
                {
                    missing.push_back({entity, std::string(entry.field), reference, entry.kind, &world, root});
                }
                else if (it->second == AssetFile::Unchecked && complete)
                {
                    *complete = false;
                }
            }
        }
        return missing;
    }

    AssetDropResult RelinkWorldAsset(::World& world, const std::filesystem::path& projectRoot,
                                     const MissingWorldAsset& missing, const std::string& replacement,
                                     const std::function<std::string()>& snapshot,
                                     const InspectorPendingWorldEdit::CommitFn& commit)
    {
        const auto* entry = FindWorldAssetField("MeshRenderer", missing.field);
        if (!entry || entry->kind != missing.kind || missing.document != &world)
        {
            return AssetDropResult::Rejected;
        }
        const auto& registry = world.GetRegistry();
        const auto* renderer =
            registry.valid(missing.entity) ? registry.try_get<EcsMeshRenderer>(missing.entity) : nullptr;
        if (!renderer)
        {
            return AssetDropResult::NoComponent;
        }

        const auto root = ActiveRoot(projectRoot);
        if (root.empty() || root != missing.projectRoot || (renderer->*(entry->member)) != missing.reference ||
            InspectReference(root, missing.reference, entry->kind) != AssetFile::Missing ||
            InspectReference(root, replacement, entry->kind) != AssetFile::Present)
        {
            return AssetDropResult::Rejected;
        }
        return ApplyWorldAssetDrop(world, missing.entity, entry->component, entry->field, replacement, snapshot,
                                   commit);
    }
} // namespace SparkEditor
