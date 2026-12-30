/**
 * @file MaterialEditorMaterialParser.h
 * @brief Shared material schema and production text-parser entry for editor files and fuzzing.
 */
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
namespace SparkEditor
{
    struct MaterialDefinition;
    inline constexpr std::size_t kMaxMaterialTextBytes = std::size_t{16} * 1024u * 1024u;
    /// @brief Append the editor's standard PBR parameters and texture slots.
    void InitializeStandardPBRParameters(MaterialDefinition& material);
    /// Borrowed input, owning output. Allocates text. Any thread with exclusive output ownership.
    /// Rejection preserves output. Float serialization uses classic locale and round-trip precision.
    bool SerializeMaterialText(const MaterialDefinition& material, std::string& text);
    /// Parse into a temporary definition. Rejection preserves output, acceptance preserves filePath.
    /// Allocates a bounded decoded definition. Caller exclusively owns output, with no UI thread requirement.
    bool ParseMaterialText(std::string_view text, MaterialDefinition& material);
} // namespace SparkEditor
