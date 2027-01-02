/** @file AssetBrowserFilters.h
 * @brief Headless asset kind, health and structured search rules.
 * Pure helpers borrow input, retain no references and are safe on any thread. No allocations.
 */
#pragma once

#include "SparkUI/TextFilter.h"
#include <array>
#include <cstddef>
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

    // At most 64 one-byte terms and 63 separators can fit in the browser's search box.
    inline constexpr std::size_t kAssetSearchCapacity = 128;

    /// Parse once per grid draw. Terms borrow the query text and never retain a filename.
    /// Invalid expressions match nothing, including when a misspelled field or value is negated.
    class AssetFilter
    {
      public:
        explicit AssetFilter(AssetFilterQuery query) noexcept : m_typeMask(query.typeMask)
        {
            while (true)
            {
                const auto start = query.text.find_first_not_of(kSpaces);
                if (start == std::string_view::npos)
                {
                    return;
                }
                if (m_count == m_terms.size())
                {
                    m_error = "Too many search terms.";
                    return;
                }
                query.text.remove_prefix(start);
                m_error = ParseTerm(query.text, m_terms[m_count]);
                if (m_error)
                {
                    return;
                }
                ++m_count;
            }
        }

        [[nodiscard]] const char* Error() const noexcept { return m_error; }

        [[nodiscard]] bool Matches(std::string_view filename, AssetHealth health) const noexcept
        {
            const auto separator = filename.find_last_of("/\\");
            auto leaf = filename;
            if (separator != std::string_view::npos)
            {
                leaf.remove_prefix(separator + 1);
            }
            const auto dot = leaf.find_last_of('.');
            std::string_view extension;
            if (dot != 0 && dot != std::string_view::npos)
            {
                extension = leaf;
                extension.remove_prefix(dot + 1);
            }
            const auto kind = ClassifyAssetKind(extension);
            return (m_typeMask == 0 || (m_typeMask & AssetKindBit(kind)) != 0) &&
                   MatchesTerms(filename, AssetKindLabel(kind), extension, AssetHealthLabel(health));
        }

        [[nodiscard]] bool MatchesFolder(std::string_view name) const noexcept
        {
            // Even a folder named "textures.png" has neither a file extension nor a sidecar status.
            return m_typeMask == 0 && MatchesTerms(name, "Folder", {}, {});
        }

      private:
        static constexpr std::string_view kSpaces = " \t\r\n";

        enum class Field : std::uint8_t
        {
            Name,
            Type,
            Extension,
            Status
        };

        struct Term
        {
            std::string_view value;
            Field field = Field::Name;
            bool negate = false;
        };

        static const char* ParseTerm(std::string_view& text, Term& term) noexcept
        {
            term.negate = text.front() == '-';
            if (term.negate)
            {
                text.remove_prefix(1);
            }
            const auto split = text.find_first_of(":\" \t\r\n");
            if (split != std::string_view::npos && text[split] == ':')
            {
                const std::string_view field(text.data(), split);
                if (EqualAssetWord(field, "type"))
                {
                    term.field = Field::Type;
                }
                else if (EqualAssetWord(field, "ext"))
                {
                    term.field = Field::Extension;
                }
                else if (EqualAssetWord(field, "status"))
                {
                    term.field = Field::Status;
                }
                else if (!EqualAssetWord(field, "name"))
                {
                    return "Search by name, type, ext or status. Try type:Mesh.";
                }
                text.remove_prefix(split + 1);
            }

            if (text.starts_with('"'))
            {
                text.remove_prefix(1);
                const auto end = text.find('"');
                if (end == std::string_view::npos)
                {
                    return "Close the quoted search phrase.";
                }
                term.value = std::string_view(text.data(), end);
                text.remove_prefix(end + 1);
                if (!text.empty() && kSpaces.find(text.front()) == std::string_view::npos)
                {
                    return "Separate search terms with a space.";
                }
            }
            else
            {
                const auto end = text.find_first_of(kSpaces);
                term.value = end == std::string_view::npos ? text : std::string_view(text.data(), end);
                text.remove_prefix(term.value.size());
                if (term.value.find('"') != std::string_view::npos)
                {
                    return "Put quotes around the entire value.";
                }
            }
            if (term.value.empty() || term.value.find('\0') != std::string_view::npos)
            {
                return "Enter a value for each search term.";
            }
            if (term.field == Field::Extension)
            {
                if (term.value.starts_with('.'))
                {
                    term.value.remove_prefix(1);
                }
                if (term.value.empty() || term.value.find_first_of("./\\: \t\r\n") != std::string_view::npos)
                {
                    return "Use a file extension such as ext:png.";
                }
            }
            if (term.field == Field::Type && !EqualAssetWord(term.value, "Folder"))
            {
                for (unsigned i = 0; i <= static_cast<unsigned>(AssetKind::Script); ++i)
                {
                    if (EqualAssetWord(term.value, AssetKindLabel(static_cast<AssetKind>(i))))
                    {
                        return nullptr;
                    }
                }
                return "Unknown type. Use a type shown above, Folder or Other.";
            }
            if (term.field == Field::Status)
            {
                for (unsigned i = 0; i <= static_cast<unsigned>(AssetHealth::UnsafePath); ++i)
                {
                    if (EqualAssetWord(term.value, AssetHealthLabel(static_cast<AssetHealth>(i))))
                    {
                        return nullptr;
                    }
                }
                return R"(Use Valid, Stale, Missing, "Missing sidecar", "Zero byte" or "Unsafe path".)";
            }
            return nullptr;
        }

        bool MatchesTerms(std::string_view name, std::string_view type, std::string_view extension,
                          std::string_view status) const noexcept
        {
            if (m_error)
            {
                return false;
            }
            for (std::size_t i = 0; i < m_count; ++i)
            {
                const auto& term = m_terms[i];
                const bool matches = term.field == Field::Name        ? Spark::Ui::ContainsIgnoreCase(name, term.value)
                                     : term.field == Field::Type      ? EqualAssetWord(type, term.value)
                                     : term.field == Field::Extension ? EqualAssetWord(extension, term.value)
                                                                      : EqualAssetWord(status, term.value);
                if (matches == term.negate)
                {
                    return false;
                }
            }
            return true;
        }

        std::array<Term, kAssetSearchCapacity / 2> m_terms{};
        std::size_t m_count = 0;
        std::uint32_t m_typeMask;
        const char* m_error = nullptr;
    };

    [[nodiscard]] inline bool MatchesAssetFilter(std::string_view filename, AssetHealth health,
                                                 AssetFilterQuery query) noexcept
    {
        return AssetFilter(query).Matches(filename, health);
    }
} // namespace SparkEditor::AssetBrowserDetail
