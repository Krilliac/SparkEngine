/**
 * @file BatchOutputPath.h
 * @brief Containment-safe relative path for SparkShaderCompiler -batch -o outputs.
 *
 * Thread affinity: any thread (pure function, no filesystem access).
 * Ownership: returns a value; holds no state.
 * Allocation: temporary path strings and the returned path (offline tool).
 */

#pragma once

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>

namespace SparkShaderCompiler
{
    inline std::filesystem::path PortablePath(const std::filesystem::path& path)
    {
        using Char = std::filesystem::path::value_type;
        auto text = path.native();
        std::replace(text.begin(), text.end(), static_cast<Char>('\\'), static_cast<Char>('/'));
        return std::filesystem::path(text);
    }

    // Use the same artifact namespace on case-sensitive build hosts and Windows.
    inline std::u8string BatchOutputKey(const std::filesystem::path& path)
    {
        auto key = PortablePath(path).lexically_normal().generic_u8string();
        for (auto& ch : key)
        {
            if (ch >= u8'A' && ch <= u8'Z')
                ch = static_cast<char8_t>(ch + (u8'a' - u8'A'));
        }
        return key;
    }

    /**
     * @brief Path of @p source relative to @p batchRoot, computed lexically.
     *
     * The result is joined under the -o directory, so it must never leave it. It is
     * derived purely from the spelling of the path the directory iterator returned:
     * std::filesystem::relative() is not used because it resolves symlinks and
     * junctions (weakly_canonical), which turned `<batch>/x.hlsl -> /elsewhere/x.hlsl`
     * into `../../elsewhere/x.hlsl` and wrote the artifact outside the output directory.
     *
     * @param source    A discovered shader path (normally `batchRoot / ...`).
     * @param batchRoot The -batch directory as given on the command line.
     * @return The relative path, or std::nullopt when it is empty, absolute, rooted, or
     *         contains a `.`, `..` or empty component (the caller must refuse the plan).
     */
    inline std::optional<std::filesystem::path> SafeBatchRelativePath(const std::filesystem::path& source,
                                                                      const std::filesystem::path& batchRoot)
    {
        namespace fs = std::filesystem;

        // "shaders/" normalises to "shaders/", whose trailing empty element would count
        // as a directory level in lexically_relative; drop it.
        if (source.empty() || batchRoot.empty() ||
            source.native().find(fs::path::value_type{}) != fs::path::string_type::npos ||
            batchRoot.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
            return std::nullopt;

        fs::path root = PortablePath(batchRoot);
        if (!root.empty() && !root.has_filename())
            root = root.parent_path();

        // Strip the caller's root before normalization. A parent reference inside
        // that root is valid, but one in the discovered suffix could cross a link.
        const fs::path relative = PortablePath(source).lexically_relative(root);
        if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
            return std::nullopt;

        for (const fs::path& component : relative)
        {
            const auto name = BatchOutputKey(component);
            if (name.empty() || name.back() == u8'.' || name.back() == u8' ' ||
                name.find_first_of(u8":*?\"<>|") != std::u8string::npos ||
                std::any_of(name.begin(), name.end(), [](char8_t ch) { return ch < 32; }))
                return std::nullopt;

            // Windows recognizes device aliases even with a shader extension.
            auto stem = name.substr(0, name.find(u8'.'));
            while (!stem.empty() && stem.back() == u8' ')
                stem.pop_back();
            if (stem == u8"con" || stem == u8"aux" || stem == u8"nul" || stem == u8"prn" || stem == u8"conin$" ||
                stem == u8"conout$" ||
                ((stem.starts_with(u8"com") || stem.starts_with(u8"lpt")) &&
                 ((stem.size() == 4 && stem[3] >= u8'1' && stem[3] <= u8'9') || stem.substr(3) == u8"\u00b9" ||
                  stem.substr(3) == u8"\u00b2" || stem.substr(3) == u8"\u00b3")))
                return std::nullopt;
        }
        return relative;
    }
} // namespace SparkShaderCompiler
