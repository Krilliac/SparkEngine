/** @file AssetBrowserFilters.h
 * @brief Headless asset kind, health and structured search rules.
 * Pure helpers borrow input, retain no references and are safe on any thread. No allocations.
 */
#pragma once

#include "SparkUI/TextFilter.h"
#include <cstdint>
#include <string_view>

namespace SparkEditor::AssetBrowserDetail
{
    enum class AssetKind : std::uint8_t
    {
        Other,
        Mesh,
        Material,
        Texture,
        Audio,
        Prefab,
        Scene,
        Script
    };

    enum class AssetHealth : std::uint8_t
    {
        Valid,
        MissingSidecar,
        ZeroByte,
        Stale,
        Missing,
        UnsafePath
    };

    /// Owning snapshot of filesystem facts. Value semantics, no thread affinity or allocations.
    struct AssetHealthFacts
    {
        bool exists = true;
        bool regular = true;
        bool confined = true;
        std::uintmax_t bytes = 1;
        bool sidecarRequired = false;
        bool sidecarExists = false;
        bool sidecarStale = false;
    };

    [[nodiscard]] inline AssetHealth ClassifyAssetHealth(const AssetHealthFacts& facts) noexcept
    {
        if (!facts.confined)
        {
            return AssetHealth::UnsafePath;
        }
        if (!facts.exists || !facts.regular)
        {
            return AssetHealth::Missing;
        }
        if (facts.bytes == 0)
        {
            return AssetHealth::ZeroByte;
        }
        if (facts.sidecarRequired && !facts.sidecarExists)
        {
            return AssetHealth::MissingSidecar;
        }
        return facts.sidecarExists && facts.sidecarStale ? AssetHealth::Stale : AssetHealth::Valid;
    }

    [[nodiscard]] inline bool EqualAssetWord(std::string_view left, std::string_view right) noexcept
    {
        return left.size() == right.size() && Spark::Ui::ContainsIgnoreCase(left, right);
    }

    [[nodiscard]] inline AssetKind ClassifyAssetKind(std::string_view extension) noexcept
    {
        if (!extension.empty() && extension.front() == '.')
        {
            extension.remove_prefix(1);
        }
        const auto is = [extension](std::string_view candidate) { return EqualAssetWord(extension, candidate); };
        if (is("fbx") || is("obj") || is("gltf") || is("glb") || is("mesh"))
        {
            return AssetKind::Mesh;
        }
        if (is("mat") || is("material") || is("spkmat"))
        {
            return AssetKind::Material;
        }
        if (is("png") || is("jpg") || is("jpeg") || is("tga") || is("bmp") || is("dds") || is("ktx") || is("ktx2") ||
            is("hdr") || is("exr"))
        {
            return AssetKind::Texture;
        }
        if (is("wav") || is("mp3") || is("ogg") || is("flac"))
        {
            return AssetKind::Audio;
        }
        if (is("prefab") || is("sparkprefab"))
        {
            return AssetKind::Prefab;
        }
        if (is("scene") || is("sparkscene") || is("map"))
        {
            return AssetKind::Scene;
        }
        if (is("cpp") || is("h") || is("hpp") || is("lua") || is("as") || is("cs") || is("py"))
        {
            return AssetKind::Script;
        }
        return AssetKind::Other;
    }

    [[nodiscard]] inline constexpr std::uint32_t AssetKindBit(AssetKind kind) noexcept
    {
        const auto index = static_cast<unsigned>(kind);
        return index <= static_cast<unsigned>(AssetKind::Script) ? (std::uint32_t{1} << index) : 0;
    }

    [[nodiscard]] inline constexpr std::string_view AssetKindLabel(AssetKind kind) noexcept
    {
        switch (kind)
        {
        case AssetKind::Mesh:
            return "Mesh";
        case AssetKind::Material:
            return "Material";
        case AssetKind::Texture:
            return "Texture";
        case AssetKind::Audio:
            return "Audio";
        case AssetKind::Prefab:
            return "Prefab";
        case AssetKind::Scene:
            return "Scene";
        case AssetKind::Script:
            return "Script";
        default:
            return "Other";
        }
    }

    [[nodiscard]] inline constexpr std::string_view AssetHealthLabel(AssetHealth health) noexcept
    {
        switch (health)
        {
        case AssetHealth::Valid:
            return "Valid";
        case AssetHealth::MissingSidecar:
            return "Missing sidecar";
        case AssetHealth::ZeroByte:
            return "Zero byte";
        case AssetHealth::Stale:
            return "Stale";
        case AssetHealth::Missing:
            return "Missing";
        default:
            return "Unsafe path";
        }
    }

    /// Borrowed query, valid for one call. Selected type bits are ORed and intersect the text query.
    struct AssetFilterQuery
    {
        std::string_view text;
        std::uint32_t typeMask = 0;
    };

    /// Terms are ANDed. Supports type:Mesh, ext:png, status:Stale and '-' negation.
    /// Quoted values support spaces. Invalid or unknown fields fail closed, including negated ones.
    [[nodiscard]] inline bool MatchesAssetFilter(std::string_view filename, AssetHealth health,
                                                 AssetFilterQuery query) noexcept
    {
        const auto separator = filename.find_last_of("/\\");
        const auto dot = filename.find_last_of('.');
        const auto extension = dot != std::string_view::npos && (separator == std::string_view::npos || dot > separator)
                                   ? filename.substr(dot + 1)
                                   : std::string_view{};
        const auto kind = ClassifyAssetKind(extension);
        if (query.typeMask != 0 && (query.typeMask & AssetKindBit(kind)) == 0)
        {
            return false;
        }
        while (!query.text.empty())
        {
            const auto start = query.text.find_first_not_of(" \t\r\n");
            if (start == std::string_view::npos)
            {
                break;
            }
            query.text.remove_prefix(start);
            const bool negate = query.text.front() == '-';
            if (negate)
            {
                query.text.remove_prefix(1);
            }
            const auto colon = query.text.find(':');
            const auto whitespace = query.text.find_first_of(" \t\r\n");
            std::string_view field;
            if (colon != std::string_view::npos && (whitespace == std::string_view::npos || colon < whitespace))
            {
                field = query.text.substr(0, colon);
                query.text.remove_prefix(colon + 1);
                if (field.empty())
                {
                    return false;
                }
            }
            if (query.text.empty())
            {
                return false;
            }
            const bool quoted = query.text.front() == '"';
            if (quoted)
            {
                query.text.remove_prefix(1);
            }
            const auto end = query.text.find_first_of(quoted ? "\"" : " \t\r\n");
            if (quoted && end == std::string_view::npos)
            {
                return false;
            }
            auto value = query.text.substr(0, end);
            query.text.remove_prefix(end == std::string_view::npos ? query.text.size() : end + (quoted ? 1 : 0));
            if (value.empty() ||
                (quoted && !query.text.empty() && query.text.front() != ' ' && query.text.front() != '\t' &&
                 query.text.front() != '\r' && query.text.front() != '\n'))
            {
                return false;
            }
            bool matches = false;
            if (field.empty())
            {
                matches = Spark::Ui::ContainsIgnoreCase(filename, value);
            }
            else if (EqualAssetWord(field, "type"))
            {
                matches = EqualAssetWord(AssetKindLabel(kind), value);
            }
            else if (EqualAssetWord(field, "ext"))
            {
                if (value.front() == '.')
                {
                    value.remove_prefix(1);
                }
                matches = !value.empty() && EqualAssetWord(extension, value);
            }
            else if (EqualAssetWord(field, "status"))
            {
                matches = EqualAssetWord(AssetHealthLabel(health), value);
            }
            else
            {
                return false;
            }
            if (matches == negate)
            {
                return false;
            }
        }
        return true;
    }
} // namespace SparkEditor::AssetBrowserDetail
