#include "SparkAssetPipelineCore/AssetCooker.h"
#include "TextureImage.h"
#include <algorithm>
#include <bit>
#include <limits>

namespace Spark::AssetPipeline
{
    namespace
    {
        using Detail::Image;
        using Detail::Pixel;
        using Block = std::array<Pixel, 16>;
        using Buffer = std::vector<uint8_t>;

        void Append(Buffer& out, uint64_t value, unsigned bytes = 4)
        {
            for (unsigned i = 0; i < bytes; ++i)
            {
                out.push_back(static_cast<uint8_t>(value >> (8 * i)));
            }
        }

        // Farthest pair along the widest channel keeps opposing colours (e.g. red/green)
        // on the palette line, unlike independent per-channel bounding box corners.
        std::pair<Pixel, Pixel> Endpoints(const Block& block, unsigned channels)
        {
            int range = -1;
            std::pair<Pixel, Pixel> result;
            for (unsigned c = 0; c < channels; ++c)
            {
                auto [lo, hi] =
                    std::minmax_element(block.begin(), block.end(), [c](auto& a, auto& b) { return a[c] < b[c]; });
                if ((*hi)[c] - (*lo)[c] > range)
                {
                    range = (*hi)[c] - (*lo)[c];
                    result = {*lo, *hi};
                }
            }
            return result;
        }

        template <size_t N> unsigned Nearest(const std::array<Pixel, N>& palette, const Pixel& p, unsigned channels)
        {
            int best = std::numeric_limits<int>::max();
            unsigned index = 0;
            for (unsigned i = 0; i < N; ++i)
            {
                int error = 0;
                for (unsigned c = 0; c < channels; ++c)
                {
                    const int d = static_cast<int>(p[c]) - static_cast<int>(palette[i][c]);
                    error += d * d;
                }
                if (error < best)
                {
                    best = error;
                    index = i;
                }
            }
            return index;
        }

        void EncodeBC1(const Block& block, Buffer& out)
        {
            auto [a, b] = Endpoints(block, 3);
            auto pack = [](Pixel p) { return ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3); };
            auto unpack = [](int code) -> Pixel
            {
                const auto r = code >> 11;
                const auto g = (code >> 5) & 63;
                const auto b = code & 31;
                return {static_cast<uint8_t>((r << 3) | (r >> 2)), static_cast<uint8_t>((g << 2) | (g >> 4)),
                        static_cast<uint8_t>((b << 3) | (b >> 2)), 255};
            };
            const int high = std::max(pack(a), pack(b));
            const int low = std::min(pack(a), pack(b));
            Append(out, static_cast<uint64_t>(high), 2);
            Append(out, static_cast<uint64_t>(low), 2);
            std::array<Pixel, 4> palette{unpack(high), unpack(low)};
            for (unsigned c = 0; c < 3; ++c)
            {
                palette[2][c] = static_cast<uint8_t>((2 * palette[0][c] + palette[1][c]) / 3);
                palette[3][c] = static_cast<uint8_t>((palette[0][c] + 2 * palette[1][c]) / 3);
            }
            uint32_t indices = 0;
            for (unsigned i = 0; i < 16; ++i)
            {
                indices |= Nearest(palette, block[i], 3) << (2 * i);
            }
            Append(out, indices);
        }

        void EncodeBC4(const Block& block, unsigned channel, Buffer& out)
        {
            auto [lo, hi] = std::minmax_element(block.begin(), block.end(),
                                                [channel](auto& a, auto& b) { return a[channel] < b[channel]; });
            const auto a = (*hi)[channel];
            const auto b = (*lo)[channel];
            out.push_back(a);
            out.push_back(b);
            std::array<Pixel, 8> palette{};
            palette[0][0] = a;
            palette[1][0] = b;
            for (unsigned i = 1; i <= 6; ++i)
            {
                palette[i + 1][0] = static_cast<uint8_t>(((7 - i) * a + i * b) / 7);
            }
            uint64_t indices = 0;
            for (unsigned i = 0; i < 16; ++i)
            {
                indices |= static_cast<uint64_t>(Nearest(palette, Pixel{block[i][channel]}, 1)) << (3 * i);
            }
            Append(out, indices, 6);
        }

        // BC7 mode 6 has one RGBA subset, 7 bits per channel plus one shared
        // low bit per endpoint, and 4-bit interpolation (anchor omits its MSB).
        void EncodeBC7(const Block& block, Buffer& out)
        {
            auto [a, b] = Endpoints(block, 4);
            for (auto* endpoint : {&a, &b})
            {
                unsigned ones = 0;
                for (auto v : *endpoint)
                {
                    ones += v & 1U;
                }
                for (auto& v : *endpoint)
                {
                    v = static_cast<uint8_t>((v & 254U) | static_cast<unsigned>(ones >= 2));
                }
            }
            constexpr int weights[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
            std::array<Pixel, 16> palette{};
            for (unsigned i = 0; i < 16; ++i)
            {
                for (unsigned c = 0; c < 4; ++c)
                {
                    palette[i][c] = static_cast<uint8_t>(((64 - weights[i]) * a[c] + weights[i] * b[c] + 32) >> 6);
                }
            }
            const bool swap = Nearest(palette, block[0], 4) >= 8;
            if (swap)
            {
                std::swap(a, b);
            }
            uint64_t bits = 64;
            for (unsigned c = 0; c < 4; ++c)
            {
                bits |= static_cast<uint64_t>(a[c] >> 1) << (7 + 14 * c);
                bits |= static_cast<uint64_t>(b[c] >> 1) << (14 + 14 * c);
            }
            Append(out, bits | (static_cast<uint64_t>(a[0] & 1U) << 63), 8);
            bits = b[0] & 1U;
            for (unsigned i = 0; i < 16; ++i)
            {
                const unsigned index = Nearest(palette, block[i], 4);
                bits |= static_cast<uint64_t>(swap ? 15 - index : index) << (i == 0 ? 1 : 4 * i);
            }
            Append(out, bits, 8);
        }

        Image Downsample(const Image& src)
        {
            Image dst{std::max(1U, src.width / 2), std::max(1U, src.height / 2), {}};
            dst.pixels.resize(static_cast<size_t>(dst.width) * dst.height);
            // Partition both axes so the last texel also contributes for odd dimensions.
            for (uint32_t y = 0; y < dst.height; ++y)
            {
                for (uint32_t x = 0; x < dst.width; ++x)
                {
                    unsigned sums[4] = {};
                    unsigned count = 0;
                    const auto jBegin = static_cast<uint64_t>(y) * src.height / dst.height;
                    const auto jEnd = static_cast<uint64_t>(y + 1) * src.height / dst.height;
                    const auto iBegin = static_cast<uint64_t>(x) * src.width / dst.width;
                    const auto iEnd = static_cast<uint64_t>(x + 1) * src.width / dst.width;
                    for (auto j = jBegin; j < jEnd; ++j)
                    {
                        for (auto i = iBegin; i < iEnd; ++i)
                        {
                            for (unsigned c = 0; c < 4; ++c)
                            {
                                sums[c] += src.pixels[static_cast<size_t>(j) * src.width + static_cast<size_t>(i)][c];
                            }
                            ++count;
                        }
                    }
                    for (unsigned c = 0; c < 4; ++c)
                    {
                        dst.pixels[static_cast<size_t>(y) * dst.width + x][c] =
                            static_cast<uint8_t>((sums[c] + count / 2) / count);
                    }
                }
            }
            return dst;
        }

        void Compress(const Image& image, TextureFormat format, Buffer& out)
        {
            for (unsigned y = 0; y < image.height; y += 4)
            {
                for (unsigned x = 0; x < image.width; x += 4)
                {
                    Block block{};
                    for (unsigned i = 0; i < 16; ++i)
                    {
                        const auto row = static_cast<size_t>(std::min(y + i / 4, image.height - 1));
                        const auto col = static_cast<size_t>(std::min(x + i % 4, image.width - 1));
                        block[i] = image.pixels[row * image.width + col];
                    }
                    switch (format)
                    {
                    case TextureFormat::BC3:
                        EncodeBC4(block, 3, out);
                        [[fallthrough]];
                    case TextureFormat::BC1:
                        EncodeBC1(block, out);
                        break;
                    case TextureFormat::BC4:
                        EncodeBC4(block, 0, out);
                        break;
                    case TextureFormat::BC5:
                        EncodeBC4(block, 0, out);
                        EncodeBC4(block, 1, out);
                        break;
                    case TextureFormat::BC7:
                        EncodeBC7(block, out);
                        break;
                    }
                }
            }
        }
    } // namespace

    bool TextureCookProcessor::Cook(std::span<const uint8_t> source, std::string_view filename, TextureFormat format,
                                    Buffer& output, std::string& error)
    {
        output.clear();
        error.clear();
        Image image;
        if (format != TextureFormat::BC1 && format != TextureFormat::BC3 && format != TextureFormat::BC4 &&
            format != TextureFormat::BC5 && format != TextureFormat::BC7)
        {
            error = "invalid block compression format";
            return false;
        }
        if (!Detail::DecodeImage(source, filename, image))
        {
            error = "invalid, oversized or unsupported texture: " + std::string(filename);
            return false;
        }
        const unsigned levels = std::bit_width(std::max(image.width, image.height));
        // LE v1 header: magic, u16 container version, five u32 fields,
        // then one (u32 absolute offset, u32 byte length) per level.
        output = {'S', 'P', 'K', 'T', 'E', 'X', 1, 0};
        Append(output, image.width);
        Append(output, image.height);
        Append(output, levels);
        Append(output, static_cast<uint8_t>(format));
        Append(output, Version);
        unsigned offset = 28 + 8 * levels;
        const unsigned bytes = (format == TextureFormat::BC1 || format == TextureFormat::BC4) ? 8 : 16;
        for (unsigned i = 0; i < levels; ++i)
        {
            const unsigned size =
                ((std::max(1U, image.width >> i) + 3) / 4) * ((std::max(1U, image.height >> i) + 3) / 4) * bytes;
            Append(output, offset);
            Append(output, size);
            offset += size;
        }
        output.reserve(offset);
        for (unsigned i = 0; i < levels; ++i)
        {
            Compress(image, format, output);
            if (i + 1 < levels)
            {
                image = Downsample(image);
            }
        }
        return true;
    }
} // namespace Spark::AssetPipeline
