/// @file MaterialPreviewTexture.h
/// UI-thread cache of one project albedo. Decode from a single bounded snapshot only when the asset changes.
#pragma once

#include "AssetBrowserPathUtils.h"
#include "MaterialPreviewShading.h"
#include "../Utils/EditorFileRead.h"
#include "SparkUI/Color.h"
#include "Utils/SaveFileDurability.h"
#include <charconv>
#include <cstring>
#include <string_view>
#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
#include "../../../SparkAssetPipelineCore/src/TextureImage.h"
#endif

namespace SparkEditor::MaterialPreview
{
    inline constexpr std::uintmax_t kEncodedLimit = 8ULL * 1024 * 1024;

    // The cooker's native budget permits much larger images. Check dimensions before asking it to allocate.
    inline bool FitsPreviewBudget(std::string_view bytes, std::string_view filename) noexcept
    {
        const auto dot = filename.rfind('.');
        if (dot == std::string_view::npos || bytes.size() < 12 || bytes.size() > kEncodedLimit)
        {
            return false;
        }
        auto extension = filename;
        extension.remove_prefix(dot);
        const auto byte = [&](int i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])); };
        const auto le16 = [&](int i) { return byte(i) | (byte(i + 1) << 8); };
        const auto le32 = [&](int i) { return le16(i) | (le16(i + 2) << 16); };
        const auto be32 = [&](int i)
        { return (byte(i) << 24) | (byte(i + 1) << 16) | (byte(i + 2) << 8) | byte(i + 3); };
        using AssetBrowserDetail::EqualAssetWord;
        std::uint32_t w = 0, h = 0;
        if (EqualAssetWord(extension, ".png") && bytes.size() >= 24 && std::string_view(bytes.data() + 12, 4) == "IHDR")
        {
            w = be32(16);
            h = be32(20);
        }
        else if (EqualAssetWord(extension, ".tga") && bytes.size() >= 18)
        {
            w = le16(12);
            h = le16(14);
        }
        else if (EqualAssetWord(extension, ".bmp") && bytes.size() >= 26)
        {
            w = le32(18);
            h = le32(22);
            if (h >> 31)
            {
                h = 0U - h;
            }
        }
        else if (EqualAssetWord(extension, ".rgba") || EqualAssetWord(extension, ".raw"))
        {
            w = le32(4);
            h = le32(8);
        }
        else if (EqualAssetWord(extension, ".hdr"))
        {
            const auto end = bytes.find("\n\n");
            if (end == std::string_view::npos)
            {
                return false;
            }
            auto resolution = bytes;
            resolution.remove_prefix(end + 2);
            if (!resolution.starts_with("-Y "))
            {
                return false;
            }
            const auto* last = bytes.data() + bytes.size();
            const auto row = std::from_chars(bytes.data() + end + 5, last, h);
            if (row.ec != std::errc{} || last - row.ptr < 4 || std::string_view(row.ptr, 4) != " +X " ||
                std::from_chars(row.ptr + 4, last, w).ec != std::errc{})
            {
                return false;
            }
        }
        return w > 0 && h > 0 && w <= 2048 && h <= 2048;
    }

    inline Image DecodeAlbedo(std::string_view bytes, std::string_view filename)
    {
#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
        if (!FitsPreviewBudget(bytes, filename))
        {
            return {};
        }
        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
        Spark::AssetPipeline::Detail::Image decoded;
        if (!Spark::AssetPipeline::Detail::DecodeImage({data, bytes.size()}, filename, decoded) || decoded.width == 0 ||
            decoded.height == 0 || decoded.width > 2048 || decoded.height > 2048 ||
            decoded.pixels.size() != static_cast<std::size_t>(decoded.width) * decoded.height)
        {
            return {};
        }
        const int w = static_cast<int>(decoded.width), h = static_cast<int>(decoded.height);
        // Prefilter to a thumbnail before sampling at mesh vertices. Retain at most 64 KiB per panel.
        Image image{std::min(w, 128), std::min(h, 128), {}};
        if (image.width == w && image.height == h)
        {
            // Preserve exact RGBA bytes, including hidden color, when no filtering is needed.
            static_assert(sizeof(Spark::AssetPipeline::Detail::Pixel) == 4);
            image.rgba.resize(decoded.pixels.size() * 4);
            std::memcpy(image.rgba.data(), decoded.pixels.data(), image.rgba.size());
            return image;
        }

        static const auto linear = []
        {
            std::array<float, 256> lookup{};
            for (std::size_t i = 0; i < lookup.size(); ++i)
            {
                lookup[i] = Spark::Ui::SrgbToLinear(static_cast<float>(i) / 255.0f);
            }
            return lookup;
        }();
        image.rgba.reserve(static_cast<std::size_t>(image.width) * image.height * 4);
        for (int y = 0; y < image.height; ++y)
        {
            const int top = y * h / image.height, bottom = (y + 1) * h / image.height;
            for (int x = 0; x < image.width; ++x)
            {
                const int left = x * w / image.width, right = (x + 1) * w / image.width;
                const int count = (right - left) * (bottom - top);
                // Accumulate premultiplied linear light. Alpha stays linear and its byte scale cancels on division.
                float light[3]{};
                int alphaSum = 0;
                for (int row = top; row < bottom; ++row)
                {
                    for (int col = left; col < right; ++col)
                    {
                        const auto& pixel = decoded.pixels[row * w + col];
                        alphaSum += pixel[3];
                        for (int channel = 0; channel < 3; ++channel)
                        {
                            light[channel] += linear[pixel[channel]] * pixel[3];
                        }
                    }
                }
                const auto alpha = static_cast<std::uint8_t>((alphaSum + count / 2) / count);
                // The sampler expects straight-alpha sRGB. A fully transparent footprint has no defined color.
                for (float sum : light)
                {
                    image.rgba.push_back(alpha ? Detail::Byte(Detail::Display(sum / alphaSum, false)) : 0);
                }
                image.rgba.push_back(alpha);
            }
        }
        return image;
#else
        (void)bytes;
        (void)filename;
        return {};
#endif
    }

    inline void RefreshAlbedo(AlbedoCache& cache, const std::string& assets, const std::string& reference, double now)
    {
        namespace fs = std::filesystem;
        if (cache.root != assets || cache.reference != reference)
        {
            cache = {};
            cache.root = assets;
            cache.reference = reference;
        }
        if (now < cache.nextProbe || assets.empty() || !IsMaterialTexturePathSafe(reference))
        {
            return;
        }
        cache.nextProbe = now + 0.75;

        std::string local = reference;
        std::replace(local.begin(), local.end(), '\\', '/');
        if (local.starts_with("Assets/"))
        {
            local.erase(0, 7);
        }
        const auto root = AssetBrowserDetail::PathFromUtf8(assets);
        const auto relative = AssetBrowserDetail::PathFromUtf8(local);
        const auto path = root / relative;
        std::error_code ec;
        if (root.empty() || relative.empty() || Spark::SaveFileDurability::HasUnsafePathComponents(relative, true) ||
            !AssetBrowserDetail::IsConfinedAssetPath(root, path) ||
            Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path) || !fs::is_regular_file(path, ec))
        {
            cache.size = 0;
            cache.image = {};
            return;
        }

        const auto size = fs::file_size(path, ec);
        if (ec || size == 0 || size > kEncodedLimit)
        {
            cache.size = 0;
            cache.image = {};
            return;
        }
        const auto stamp = fs::last_write_time(path, ec);
        if (!ec && cache.size == size && cache.stamp == stamp)
        {
            return;
        }
        cache.size = 0;
        cache.image = {};
        std::string bytes;
        if (ec || ReadRegularFileBounded(path, kEncodedLimit, bytes) != BoundedReadStatus::Ok || bytes.size() != size ||
            fs::last_write_time(path, ec) != stamp || ec)
        {
            return;
        }

        // Remember unsupported formats as well, so a bad texture is not decoded on every probe.
        cache.stamp = stamp;
        cache.size = size;
        cache.image = DecodeAlbedo(bytes, AssetBrowserDetail::PathToUtf8(path.extension()));
    }
} // namespace SparkEditor::MaterialPreview
