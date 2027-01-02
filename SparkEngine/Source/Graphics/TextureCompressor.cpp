/**
 * @file TextureCompressor.cpp
 * @brief GPU texture compression implementation
 */

#include "TextureCompressor.h"
#include "TextureBlockCompression.h"

#include "Utils/LogMacros.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

namespace Spark::Graphics
{

    TextureCompressor& TextureCompressor::GetInstance()
    {
        static TextureCompressor instance;
        return instance;
    }

    uint32_t TextureCompressor::CalculateMipLevels(uint32_t width, uint32_t height)
    {
        uint32_t levels = 1;
        uint32_t dim = std::max(width, height);
        while (dim > 1)
        {
            dim >>= 1;
            levels++;
        }
        return levels;
    }

    uint32_t TextureCompressor::GetBlockSize(TextureCompressionFormat format)
    {
        switch (format)
        {
        case TextureCompressionFormat::BC1:
        case TextureCompressionFormat::BC4:
            return 8;
        case TextureCompressionFormat::BC3:
        case TextureCompressionFormat::BC5:
        case TextureCompressionFormat::BC7:
        case TextureCompressionFormat::ASTC_4x4:
        case TextureCompressionFormat::ASTC_6x6:
        case TextureCompressionFormat::ASTC_8x8:
            return 16;
        case TextureCompressionFormat::Uncompressed:
        case TextureCompressionFormat::Neural:
            return 0;
        }
        return 0;
    }

    size_t TextureCompressor::EstimateCompressedSize(uint32_t width, uint32_t height, TextureCompressionFormat format)
    {
        if (width == 0 || height == 0)
        {
            return 0;
        }
        if (format == TextureCompressionFormat::Uncompressed)
        {
            return width > SIZE_MAX / height / 4 ? 0 : static_cast<size_t>(width) * height * 4;
        }
        const size_t blockSize = GetBlockSize(format);
        const size_t blocksX = 1 + (width - 1) / 4;
        const size_t blocksY = 1 + (height - 1) / 4;
        if (!blockSize || blocksX > SIZE_MAX / blocksY / blockSize)
        {
            return 0;
        }
        return blocksX * blocksY * blockSize;
    }

    std::vector<uint8_t> TextureCompressor::GenerateMipLevel(const uint8_t* src, uint32_t srcW, uint32_t srcH)
    {
        uint32_t dstW = std::max(srcW / 2, 1u);
        uint32_t dstH = std::max(srcH / 2, 1u);
        std::vector<uint8_t> dst(static_cast<size_t>(dstW) * dstH * 4);

        for (uint32_t y = 0; y < dstH; ++y)
        {
            for (uint32_t x = 0; x < dstW; ++x)
            {
                uint32_t sx = x * 2;
                size_t sy = static_cast<size_t>(y) * 2;
                uint32_t sx1 = std::min(sx + 1, srcW - 1);
                size_t sy1 = std::min<size_t>(sy + 1, srcH - 1);

                for (int c = 0; c < 4; ++c)
                {
                    uint32_t sum = src[(sy * srcW + sx) * 4 + c] + src[(sy * srcW + sx1) * 4 + c] +
                                   src[(sy1 * srcW + sx) * 4 + c] + src[(sy1 * srcW + sx1) * 4 + c];
                    dst[(static_cast<size_t>(y) * dstW + x) * 4 + c] = static_cast<uint8_t>(sum / 4);
                }
            }
        }
        return dst;
    }

    CompressedTexture TextureCompressor::Compress(const uint8_t* rgba, uint32_t width, uint32_t height,
                                                  const CompressionOptions& options)
    {
        CompressedTexture result;

        if (!rgba)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::Compress — null pixel data");
            return result;
        }
        if (width == 0 || height == 0 || width > kMaxStexDimension || height > kMaxStexDimension)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::Compress — invalid dimensions %ux%u",
                            width, height);
            return result;
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "TextureCompressor::Compress %ux%u format=%d mips=%s", width,
                        height, static_cast<int>(options.format), options.generateMipmaps ? "yes" : "no");

        result.width = width;
        result.height = height;
        result.originalSize = static_cast<size_t>(width) * height * 4;

        CompressionOptions opts = options;
        if (opts.isNormalMap && opts.format == TextureCompressionFormat::BC7)
            opts.format = TextureCompressionFormat::BC5;

        if (opts.format > TextureCompressionFormat::BC7 && opts.format != TextureCompressionFormat::Uncompressed)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::Compress unsupported format %u",
                            static_cast<unsigned>(opts.format));
            return {};
        }
        result.format = opts.format;

        // Calculate mip levels
        uint32_t mipCount = opts.generateMipmaps ? CalculateMipLevels(width, height) : 1;
        if (opts.maxMipLevels > 0)
            mipCount = std::min(mipCount, static_cast<uint32_t>(opts.maxMipLevels));
        result.mipLevels = mipCount;

        // Generate mip chain
        std::vector<std::vector<uint8_t>> mipPixels;
        mipPixels.emplace_back(rgba, rgba + result.originalSize);

        uint32_t mipW = width, mipH = height;
        for (uint32_t m = 1; m < mipCount; ++m)
        {
            auto mip = GenerateMipLevel(mipPixels.back().data(), mipW, mipH);
            mipW = std::max(mipW / 2, 1u);
            mipH = std::max(mipH / 2, 1u);
            mipPixels.push_back(std::move(mip));
        }

        // Compress each mip level
        size_t totalCompressed = 0;
        mipW = width;
        mipH = height;
        for (uint32_t m = 0; m < mipCount; ++m)
        {
            if (result.format == TextureCompressionFormat::Uncompressed)
            {
                result.mipData.push_back(mipPixels[m]);
                totalCompressed += mipPixels[m].size();
            }
            else
            {
                uint32_t blockSize = GetBlockSize(result.format);
                uint32_t blocksX = (mipW + 3) / 4;
                uint32_t blocksY = (mipH + 3) / 4;
                std::vector<uint8_t> compressed(static_cast<size_t>(blocksX) * blocksY * blockSize);

                for (uint32_t by = 0; by < blocksY; ++by)
                {
                    for (uint32_t bx = 0; bx < blocksX; ++bx)
                    {
                        // Extract 4x4 block
                        uint8_t block[64];
                        for (int py = 0; py < 4; ++py)
                        {
                            for (int px = 0; px < 4; ++px)
                            {
                                uint32_t sx = std::min(bx * 4 + px, mipW - 1);
                                uint32_t sy = std::min(by * 4 + py, mipH - 1);
                                std::memcpy(&block[(py * 4 + px) * 4],
                                            &mipPixels[m][(static_cast<size_t>(sy) * mipW + sx) * 4], 4);
                            }
                        }

                        uint8_t* dst = &compressed[(static_cast<size_t>(by) * blocksX + bx) * blockSize];
                        switch (result.format)
                        {
                        case TextureCompressionFormat::BC1:
                            CompressBlockBC1(block, dst);
                            break;
                        case TextureCompressionFormat::BC3:
                            CompressBlockBC3(block, dst);
                            break;
                        case TextureCompressionFormat::BC4:
                            CompressBlockBC4(block, dst);
                            break;
                        case TextureCompressionFormat::BC5:
                            CompressBlockBC5(block, dst);
                            break;
                        case TextureCompressionFormat::BC7:
                            CompressBlockBC7(block, dst);
                            break;
                        default:
                            return {};
                        }
                    }
                }

                totalCompressed += compressed.size();
                result.mipData.push_back(std::move(compressed));
            }

            mipW = std::max(mipW / 2, 1u);
            mipH = std::max(mipH / 2, 1u);
        }

        result.compressedSize = totalCompressed;
        result.compressionRatio = (result.originalSize > 0)
                                      ? static_cast<float>(totalCompressed) / static_cast<float>(result.originalSize)
                                      : 1.0f;

        m_texturesCompressed++;
        m_totalBytesProcessed += result.originalSize;
        m_totalBytesOutput += totalCompressed;

        return result;
    }

    std::vector<uint8_t> TextureCompressor::Decompress(const CompressedTexture& tex, uint32_t mipLevel)
    {
        if (mipLevel >= 32 || mipLevel >= tex.mipLevels || mipLevel >= tex.mipData.size() || !tex.width ||
            !tex.height || tex.width > kMaxStexDimension || tex.height > kMaxStexDimension ||
            mipLevel >= CalculateMipLevels(tex.width, tex.height))
        {
            return {};
        }

        const uint32_t w = std::max(tex.width >> mipLevel, 1u);
        const uint32_t h = std::max(tex.height >> mipLevel, 1u);
        if (tex.format > TextureCompressionFormat::BC7 && tex.format != TextureCompressionFormat::Uncompressed)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::Decompress unsupported format %u",
                            static_cast<unsigned>(tex.format));
            return {};
        }
        const auto& data = tex.mipData[mipLevel];
        if (data.size() != EstimateCompressedSize(w, h, tex.format))
        {
            return {};
        }
        if (tex.format == TextureCompressionFormat::Uncompressed)
        {
            return data;
        }
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
        const auto blockSize = GetBlockSize(tex.format);
        size_t offset = 0;
        for (uint32_t y = 0; y < h; y += 4)
        {
            for (uint32_t x = 0; x < w; x += 4)
            {
                uint8_t pixels[64]{};
                if (!DecodeBlock(tex.format, data.data() + offset, pixels))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "TextureCompressor::Decompress invalid compressed block at byte %zu", offset);
                    return {};
                }
                offset += blockSize;
                for (uint32_t row = 0; row < std::min(4u, h - y); ++row)
                {
                    std::memcpy(&rgba[((static_cast<size_t>(y) + row) * w + x) * 4], pixels + row * 16,
                                std::min(4u, w - x) * 4);
                }
            }
        }
        return rgba;
    }

    bool TextureCompressor::SaveCompressed(const CompressedTexture& tex, const std::string& path)
    {
        if (tex.mipLevels == 0 || tex.mipLevels > kMaxStexMipLevels || tex.mipLevels != tex.mipData.size() ||
            !tex.width || !tex.height || tex.width > kMaxStexDimension || tex.height > kMaxStexDimension ||
            tex.mipLevels > CalculateMipLevels(tex.width, tex.height))
        {
            return false;
        }
        for (uint32_t mip = 0; mip < tex.mipLevels; ++mip)
        {
            const auto expected =
                EstimateCompressedSize(std::max(1u, tex.width >> mip), std::max(1u, tex.height >> mip), tex.format);
            if (expected == 0 || expected != tex.mipData[mip].size() || expected > UINT32_MAX)
            {
                return false;
            }
        }
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::SaveCompressed failed to open '%s' for writing (errno=%d: %s)",
                            path.c_str(), errno, std::strerror(errno));
            return false;
        }

        // Magic + header
        const char magic[4] = {'S', 'T', 'E', 'X'};
        const uint32_t version = kStexVersion;
        file.write(magic, 4);
        file.write(reinterpret_cast<const char*>(&version), 4);
        file.write(reinterpret_cast<const char*>(&tex.width), 4);
        file.write(reinterpret_cast<const char*>(&tex.height), 4);
        file.write(reinterpret_cast<const char*>(&tex.format), 1);
        file.write(reinterpret_cast<const char*>(&tex.mipLevels), 4);

        // Mip sizes
        for (uint32_t m = 0; m < tex.mipLevels; ++m)
        {
            uint32_t mipSize = static_cast<uint32_t>(tex.mipData[m].size());
            file.write(reinterpret_cast<const char*>(&mipSize), 4);
        }

        // Mip data
        for (uint32_t m = 0; m < tex.mipLevels; ++m)
        {
            file.write(reinterpret_cast<const char*>(tex.mipData[m].data()), tex.mipData[m].size());
        }

        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::SaveCompressed write failure for '%s' (%ux%u, %u mips)", path.c_str(),
                            tex.width, tex.height, tex.mipLevels);
            return false;
        }
        return true;
    }

    CompressedTexture TextureCompressor::LoadCompressed(const std::string& path)
    {
        CompressedTexture tex;

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed failed to open '%s' (errno=%d: %s)", path.c_str(), errno,
                            std::strerror(errno));
            return tex;
        }

        // Every size below is file-declared and untrusted, so each one is checked
        // against the real file length before it can size an allocation.
        file.seekg(0, std::ios::end);
        const std::streamoff fileSizeOff = file.tellg();
        file.seekg(0, std::ios::beg);
        if (fileSizeOff < 0 || !file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::LoadCompressed could not size '%s'",
                            path.c_str());
            return tex;
        }
        const uint64_t fileSize = static_cast<uint64_t>(fileSizeOff);

        char magic[4]{};
        uint32_t version = 0;
        file.read(magic, 4);
        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed truncated header (could not read 4-byte magic) in '%s'",
                            path.c_str());
            return tex;
        }
        if (magic[0] != 'S' || magic[1] != 'T' || magic[2] != 'E' || magic[3] != 'X')
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed bad magic in '%s' — expected 'STEX', got "
                            "'%c%c%c%c' (0x%02x%02x%02x%02x)",
                            path.c_str(), std::isprint(static_cast<unsigned char>(magic[0])) ? magic[0] : '?',
                            std::isprint(static_cast<unsigned char>(magic[1])) ? magic[1] : '?',
                            std::isprint(static_cast<unsigned char>(magic[2])) ? magic[2] : '?',
                            std::isprint(static_cast<unsigned char>(magic[3])) ? magic[3] : '?',
                            static_cast<unsigned char>(magic[0]), static_cast<unsigned char>(magic[1]),
                            static_cast<unsigned char>(magic[2]), static_cast<unsigned char>(magic[3]));
            return tex;
        }

        uint8_t formatByte = 0;
        file.read(reinterpret_cast<char*>(&version), 4);
        file.read(reinterpret_cast<char*>(&tex.width), 4);
        file.read(reinterpret_cast<char*>(&tex.height), 4);
        file.read(reinterpret_cast<char*>(&formatByte), 1);
        file.read(reinterpret_cast<char*>(&tex.mipLevels), 4);
        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed truncated header in '%s' (version=%u, %ux%u, mips=%u)",
                            path.c_str(), version, tex.width, tex.height, tex.mipLevels);
            tex = CompressedTexture{};
            return tex;
        }

        if (version != kStexVersion)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed unsupported version %u in '%s' (expected %u)", version,
                            path.c_str(), kStexVersion);
            tex = CompressedTexture{};
            return tex;
        }
        if (formatByte > static_cast<uint8_t>(TextureCompressionFormat::Uncompressed))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "TextureCompressor::LoadCompressed unknown format %u in '%s'",
                            static_cast<unsigned>(formatByte), path.c_str());
            tex = CompressedTexture{};
            return tex;
        }
        tex.format = static_cast<TextureCompressionFormat>(formatByte);

        // Bound the dimensions first: they drive the mip-count limit, every
        // expected mip size, and the w*h*4 allocation in Decompress().
        if (tex.width == 0 || tex.height == 0 || tex.width > kMaxStexDimension || tex.height > kMaxStexDimension)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed rejected dimensions %ux%u in '%s' (limit %u)", tex.width,
                            tex.height, path.c_str(), kMaxStexDimension);
            tex = CompressedTexture{};
            return tex;
        }
        const uint32_t maxMipLevels = CalculateMipLevels(tex.width, tex.height);
        if (tex.mipLevels == 0 || tex.mipLevels > maxMipLevels || tex.mipLevels > kMaxStexMipLevels)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed rejected mip count %u in '%s' (%ux%u allows %u)",
                            tex.mipLevels, path.c_str(), tex.width, tex.height, maxMipLevels);
            tex = CompressedTexture{};
            return tex;
        }

        constexpr uint64_t kFixedHeaderBytes = 4u + 4u + 4u + 4u + 1u + 4u;
        const uint64_t headerBytes = kFixedHeaderBytes + 4ull * tex.mipLevels;

        std::vector<uint32_t> mipSizes(tex.mipLevels);
        for (uint32_t m = 0; m < tex.mipLevels; ++m)
            file.read(reinterpret_cast<char*>(&mipSizes[m]), 4);
        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed truncated mip size table in '%s' (expected %u entries)",
                            path.c_str(), tex.mipLevels);
            tex = CompressedTexture{};
            return tex;
        }

        // Each mip must be exactly the size Compress() produces for its
        // dimensions, and together they must account for the rest of the file.
        uint64_t declaredPayload = 0;
        uint32_t mipW = tex.width;
        uint32_t mipH = tex.height;
        for (uint32_t m = 0; m < tex.mipLevels; ++m)
        {
            const uint64_t expected = EstimateCompressedSize(mipW, mipH, tex.format);
            if (mipSizes[m] != expected)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                "TextureCompressor::LoadCompressed mip %u in '%s' declares %u bytes (expected %llu)", m,
                                path.c_str(), mipSizes[m], static_cast<unsigned long long>(expected));
                tex = CompressedTexture{};
                return tex;
            }
            declaredPayload += expected;
            mipW = std::max(mipW / 2, 1u);
            mipH = std::max(mipH / 2, 1u);
        }
        if (headerBytes + declaredPayload != fileSize)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "TextureCompressor::LoadCompressed '%s' is %llu bytes but its header declares %llu",
                            path.c_str(), static_cast<unsigned long long>(fileSize),
                            static_cast<unsigned long long>(headerBytes + declaredPayload));
            tex = CompressedTexture{};
            return tex;
        }

        tex.compressedSize = 0;
        for (uint32_t m = 0; m < tex.mipLevels; ++m)
        {
            std::vector<uint8_t> data(mipSizes[m]);
            file.read(reinterpret_cast<char*>(data.data()), mipSizes[m]);
            if (!file.good())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                "TextureCompressor::LoadCompressed truncated mip %u in '%s' (expected %u bytes)", m,
                                path.c_str(), mipSizes[m]);
                tex = CompressedTexture{};
                return tex;
            }
            tex.compressedSize += mipSizes[m];
            tex.mipData.push_back(std::move(data));
        }

        tex.originalSize = static_cast<size_t>(tex.width) * tex.height * 4;
        tex.compressionRatio = (tex.originalSize > 0)
                                   ? static_cast<float>(tex.compressedSize) / static_cast<float>(tex.originalSize)
                                   : 1.0f;

        return tex;
    }

    std::string TextureCompressor::Console_GetStatus() const
    {
        return "TextureCompressor: " + std::to_string(m_texturesCompressed) + " textures, " +
               std::to_string(m_totalBytesProcessed / 1024) + "KB in, " + std::to_string(m_totalBytesOutput / 1024) +
               "KB out";
    }

} // namespace Spark::Graphics
