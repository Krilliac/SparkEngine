#pragma once
#include "AssetCooker.h"

namespace Spark::AssetPipeline
{
    // Validate original spellings before CLI worker snapshotting or canonicalization.
    enum class CookPathKind
    {
        FileOrSource,
        OutputRoot,
        Manifest
    };
    [[nodiscard]] bool IsSafeCookPath(const std::filesystem::path& path,
                                      CookPathKind kind = CookPathKind::FileOrSource);

    // Shared by the batch and one-file front ends. Unknown values are errors, never raw fallback.
    inline bool ParseCookOption(std::string_view name, std::string_view value, CookOptions& options)
    {
        if (name == "--profile")
        {
            if (value == "raw")
                options.profile = CookProfile::RawPassthrough;
            else if (value == "development")
                options.profile = CookProfile::Development;
            else if (value == "shipping")
                options.profile = CookProfile::Shipping;
            else
                return false;
        }
        else if (name == "--platform")
        {
            if (value == "windows")
                options.targetPlatform = TargetPlatform::Windows;
            else if (value == "linux")
                options.targetPlatform = TargetPlatform::Linux;
            else if (value == "macos")
                options.targetPlatform = TargetPlatform::MacOS;
            else
                return false;
        }
        else if (name == "--texture-format")
        {
            if (value == "bc1")
                options.textureFormat = TextureFormat::BC1;
            else if (value == "bc3")
                options.textureFormat = TextureFormat::BC3;
            else if (value == "bc4")
                options.textureFormat = TextureFormat::BC4;
            else if (value == "bc5")
                options.textureFormat = TextureFormat::BC5;
            else if (value == "bc7")
                options.textureFormat = TextureFormat::BC7;
            else
                return false;
        }
        else if (name == "--shader-backend" &&
                 (value == "auto" || value == "vulkan" || value == "d3d11" || value == "d3d12"))
            options.shader.backend = value;
        else
            return false;
        return true;
    }

    inline constexpr char CookOptionUsage[] =
        "[--profile raw|development|shipping] [--platform windows|linux|macos] "
        "[--texture-format bc1|bc3|bc4|bc5|bc7] [--shader-backend auto|vulkan|d3d11|d3d12]";
} // namespace Spark::AssetPipeline
