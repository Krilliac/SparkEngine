/** @file AssetCooker.h @brief Deterministic headless asset-cooking primitives. */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Spark::AssetPipeline
{
    enum class CookProfile : uint8_t
    {
        RawPassthrough,
        Development,
        Shipping
    };
    enum class TargetPlatform : uint8_t
    {
        Windows,
        Linux,
        MacOS
    };
    enum class TextureFormat : uint8_t
    {
        BC1 = 1,
        BC3 = 3,
        BC4 = 4,
        BC5 = 5,
        BC7 = 7
    };

    struct ShaderCookOptions
    {
        std::string stage;
        std::string backend = "auto";
        std::string entryPoint = "main";
        std::vector<std::vector<std::string>> permutations;
        bool strictBytecode = true;
        // Optional synchronous host compiler. The processor checks its output just like an external compiler.
        std::function<bool(std::span<const uint8_t>, std::string_view stage, std::string_view backend,
                           std::string_view entryPoint, const std::vector<std::string>& defines,
                           std::vector<uint8_t>& bytecode, std::string& error)>
            compiler;
    };

    struct CookOptions
    {
        CookProfile profile = CookProfile::RawPassthrough;
        TargetPlatform targetPlatform = TargetPlatform::Windows;
        TextureFormat textureFormat = TextureFormat::BC7;
        ShaderCookOptions shader;
        bool packSpkArchive = false;
    };

    struct TextureCookProcessor
    {
        static constexpr uint32_t Version = 1;
        // Raw input is "RGBA", little-endian uint32 width and height, then tightly packed RGBA8.
        [[nodiscard]] static bool Cook(std::span<const uint8_t> source, std::string_view filename, TextureFormat format,
                                       std::vector<uint8_t>& output, std::string& error);
    };

    struct MeshOptimizeProcessor
    {
        static constexpr uint32_t Version = 1;
        [[nodiscard]] static bool Cook(std::span<const uint8_t> source, std::string_view filename,
                                       std::vector<uint8_t>& output, std::string& error);
    };

    struct ShaderCookProcessor
    {
        // Hash the effective compiler inputs independently of compiler availability or temporary paths.
        [[nodiscard]] static std::string VariantKey(std::string_view filename, const ShaderCookOptions& options);
        static constexpr uint32_t Version = 1;
        [[nodiscard]] static bool Cook(std::span<const uint8_t> source, std::string_view filename,
                                       const ShaderCookOptions& options, std::vector<uint8_t>& output,
                                       std::string& error, std::string* normalizedSourceSha256 = nullptr);
    };

    [[nodiscard]] bool ComputeSha256(std::span<const uint8_t> data, std::string& digest);
    [[nodiscard]] std::string ComputeCacheKey(std::string_view sourceSha256, CookProfile profile,
                                              TargetPlatform platform, uint32_t processorVersion,
                                              std::string_view variant = {});

    struct CookRecord
    {
        std::string path;
        std::string sha256;
        std::uintmax_t size = 0;
        bool updated = false;
        std::string sourceSha256; ///< Effective input bytes (LF-normalized for processed shaders only).
        std::string processorName = "RawPassthrough";
        uint32_t processorVersion = 1;
        std::string cacheKey;
    };

    struct CookRequest
    {
        std::filesystem::path sourceRoot;
        std::filesystem::path outputRoot;
        std::filesystem::path manifestPath;
        bool dryRun = false;
        std::function<void(const CookRecord&, std::size_t, std::size_t)> onProgress = {};
        CookOptions options = {};
    };

    struct CookResult
    {
        std::vector<CookRecord> records;
        std::string manifestSha256;
        std::string error;
        std::size_t updatedCount = 0;
        std::size_t unchangedCount = 0;
        [[nodiscard]] bool Succeeded() const noexcept { return error.empty(); }
    };

    /**
     * @brief Whether @p child resolves inside @p parent.
     *
     * Containment is decided on NORMALIZED paths: lexically_relative does not
     * normalize, so for child = <root>/a/../../etc/x the relative form is
     * "a/../../etc/x", whose FIRST component is "a" — an escape that a check
     * inspecting only the front accepts. On Windows the comparison is also
     * case-folded, because path equality is case-sensitive there while NTFS is
     * not: "C:/Build/Out" and "C:/build/out/manifest.json" name the same tree and
     * a case-sensitive compare would reject the legitimate target.
     *
     * Exposed (rather than left in an anonymous namespace) so the predicate can be
     * tested with the un-normalized and differently-cased inputs that every
     * internal call site has already canonicalized away.
     */
    [[nodiscard]] bool IsPathContained(const std::filesystem::path& child, const std::filesystem::path& parent);

    /** Return the normalized suffix inside parent, preserving child spelling; empty means outside parent. */
    [[nodiscard]] std::filesystem::path RelativePathWithin(const std::filesystem::path& child,
                                                           const std::filesystem::path& parent);

    [[nodiscard]] bool ComputeFileSha256(const std::filesystem::path& path, std::string& digest, std::string& error);
    [[nodiscard]] bool CookFile(const std::filesystem::path& source, const std::filesystem::path& output,
                                const std::string& expectedSha256, bool dryRun, bool& updated, std::string& error);
    [[nodiscard]] bool CookFile(const std::filesystem::path& source, const std::filesystem::path& output,
                                const std::string& expectedSha256, bool dryRun, bool& updated, std::string& error,
                                const CookOptions& options);
    /**
     * @brief Snapshot a regular source file whose opened handle must remain inside sourceRoot.
     * Runs synchronously, owns its temporary output, and borrows all arguments for the call.
     * Independent calls are thread-safe with distinct outputs. Source links are refused.
     */
    [[nodiscard]] bool CookFileInRoot(const std::filesystem::path& sourceRoot, const std::filesystem::path& source,
                                      const std::filesystem::path& output, bool& updated, std::string& error);
    [[nodiscard]] CookResult CookAssets(const CookRequest& request);
} // namespace Spark::AssetPipeline
