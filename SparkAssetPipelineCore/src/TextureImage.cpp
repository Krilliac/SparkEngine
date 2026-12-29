#include "TextureImage.h"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#else
#include <miniz.h>
#endif

namespace Spark::AssetPipeline::Detail
{
    namespace
    {
        using Bytes = std::span<const uint8_t>;
        uint32_t Read16(Bytes data, size_t offset)
        {
            return static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8);
        }
        uint32_t Read32(Bytes data, size_t offset)
        {
            return Read16(data, offset) | (Read16(data, offset + 2) << 16);
        }
        bool Valid(uint32_t width, uint32_t height)
        {
            return width != 0 && height != 0 && width <= 16384 && height <= 16384 &&
                   static_cast<uint64_t>(width) * height <= 32ULL * 1024 * 1024;
        }

#ifdef _WIN32
        template <class T> struct Interface
        {
            T* ptr = nullptr;
            ~Interface()
            {
                if (ptr != nullptr)
                {
                    ptr->Release();
                }
            }
        };

        bool DecodePng(Bytes data, Image& image)
        {
            struct Apartment
            {
                HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                ~Apartment()
                {
                    if (SUCCEEDED(status))
                    {
                        CoUninitialize();
                    }
                }
            } apartment;
            if (FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE)
            {
                return false;
            }
            Interface<IWICImagingFactory> factory;
            Interface<IWICStream> stream;
            Interface<IWICBitmapDecoder> decoder;
            Interface<IWICBitmapFrameDecode> frame;
            Interface<IWICFormatConverter> converter;
            UINT width = 0;
            UINT height = 0;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory.ptr))) ||
                FAILED(factory.ptr->CreateStream(&stream.ptr)) ||
                FAILED(stream.ptr->InitializeFromMemory(const_cast<BYTE*>(data.data()),
                                                        static_cast<DWORD>(data.size()))) ||
                FAILED(factory.ptr->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder.ptr)) ||
                FAILED(decoder.ptr->Initialize(stream.ptr, WICDecodeMetadataCacheOnDemand)) ||
                FAILED(decoder.ptr->GetFrame(0, &frame.ptr)) || FAILED(frame.ptr->GetSize(&width, &height)) ||
                !Valid(width, height) || FAILED(factory.ptr->CreateFormatConverter(&converter.ptr)) ||
                FAILED(converter.ptr->Initialize(frame.ptr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                                 nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            {
                return false;
            }
            image.width = width;
            image.height = height;
            image.pixels.resize(static_cast<size_t>(width) * height);
            return SUCCEEDED(
                converter.ptr->CopyPixels(nullptr, width * 4, width * height * 4, image.pixels.front().data()));
        }
#else
        uint32_t ReadBE32(const uint8_t* ptr)
        {
            return (static_cast<uint32_t>(ptr[0]) << 24) | (static_cast<uint32_t>(ptr[1]) << 16) |
                   (static_cast<uint32_t>(ptr[2]) << 8) | static_cast<uint32_t>(ptr[3]);
        }

        uint8_t PaethPredictor(uint8_t a, uint8_t b, uint8_t c)
        {
            const int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
            const int pa = std::abs(p - static_cast<int>(a));
            const int pb = std::abs(p - static_cast<int>(b));
            const int pc = std::abs(p - static_cast<int>(c));
            if (pa <= pb && pa <= pc)
            {
                return a;
            }
            return pb <= pc ? b : c;
        }

        bool DecodePng(Bytes data, Image& image)
        {
            if (data.size() < 45 || std::memcmp(data.data(), "\x89PNG\r\n\x1a\n", 8) != 0)
            {
                return false;
            }
            uint32_t width = 0;
            uint32_t height = 0;
            uint8_t colorType = 0;
            size_t bpp = 0;
            bool sawHeader = false;
            bool sawEnd = false;
            std::vector<Pixel> palette;
            std::vector<uint8_t> compressed;
            size_t pos = 8;
            while (!sawEnd)
            {
                if (data.size() - pos < 12)
                {
                    return false;
                }
                const uint32_t length = ReadBE32(data.data() + pos);
                if (length > data.size() - pos - 12)
                {
                    return false;
                }
                const uint8_t* type = data.data() + pos + 4;
                const uint8_t* chunkData = data.data() + pos + 8;
                const uint32_t storedCrc = ReadBE32(chunkData + length);
                if (static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, type, length + 4)) != storedCrc)
                {
                    return false;
                }
                const std::string_view chunk(reinterpret_cast<const char*>(type), 4);
                if (!sawHeader && chunk != "IHDR")
                {
                    return false;
                }
                if (chunk == "IHDR")
                {
                    if (sawHeader || length != 13)
                    {
                        return false;
                    }
                    width = ReadBE32(chunkData);
                    height = ReadBE32(chunkData + 4);
                    const uint8_t bitDepth = chunkData[8];
                    colorType = chunkData[9];
                    const bool supportedColor =
                        colorType == 0 || colorType == 2 || colorType == 3 || colorType == 4 || colorType == 6;
                    if (bitDepth != 8 || !supportedColor || chunkData[10] != 0 || chunkData[11] != 0 ||
                        chunkData[12] != 0 || !Valid(width, height))
                    {
                        return false;
                    }
                    bpp = colorType == 6 ? 4 : colorType == 2 ? 3 : colorType == 4 ? 2 : 1;
                    sawHeader = true;
                }
                else if (chunk == "PLTE")
                {
                    if (length == 0 || (length % 3) != 0 || length > 768)
                    {
                        return false;
                    }
                    palette.resize(length / 3);
                    for (size_t i = 0; i < palette.size(); ++i)
                    {
                        palette[i] = {chunkData[i * 3], chunkData[i * 3 + 1], chunkData[i * 3 + 2], 255};
                    }
                }
                else if (chunk == "tRNS")
                {
                    if (colorType == 3)
                    {
                        if (length > palette.size())
                        {
                            return false;
                        }
                        for (size_t i = 0; i < length; ++i)
                        {
                            palette[i][3] = chunkData[i];
                        }
                    }
                }
                else if (chunk == "IDAT")
                {
                    compressed.insert(compressed.end(), chunkData, chunkData + length);
                }
                else if (chunk == "IEND")
                {
                    if (length != 0)
                    {
                        return false;
                    }
                    sawEnd = true;
                }
                else if ((type[0] & 0x20U) == 0)
                {
                    return false;
                }
                pos += static_cast<size_t>(length) + 12;
            }
            if (compressed.empty() || pos != data.size() || (colorType == 3 && palette.empty()))
            {
                return false;
            }
            const size_t stride = static_cast<size_t>(width) * bpp;
            const size_t expected = (stride + 1) * height;
            std::vector<uint8_t> raw(expected);
            mz_ulong rawSize = static_cast<mz_ulong>(expected);
            if (mz_uncompress(raw.data(), &rawSize, compressed.data(), static_cast<mz_ulong>(compressed.size())) !=
                    MZ_OK ||
                rawSize != expected)
            {
                return false;
            }
            std::vector<uint8_t> unfiltered(stride * height, 0);
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint8_t filter = raw[static_cast<size_t>(y) * (stride + 1)];
                const uint8_t* in = &raw[static_cast<size_t>(y) * (stride + 1) + 1];
                uint8_t* out = &unfiltered[static_cast<size_t>(y) * stride];
                const uint8_t* prev = y > 0 ? &unfiltered[static_cast<size_t>(y - 1) * stride] : nullptr;
                for (size_t x = 0; x < stride; ++x)
                {
                    const uint8_t left = x >= bpp ? out[x - bpp] : 0;
                    const uint8_t up = prev != nullptr ? prev[x] : 0;
                    const uint8_t upLeft = (prev != nullptr && x >= bpp) ? prev[x - bpp] : 0;
                    uint8_t predictor = 0;
                    if (filter == 0)
                    {
                        predictor = 0;
                    }
                    else if (filter == 1)
                    {
                        predictor = left;
                    }
                    else if (filter == 2)
                    {
                        predictor = up;
                    }
                    else if (filter == 3)
                    {
                        predictor = static_cast<uint8_t>((static_cast<int>(left) + static_cast<int>(up)) / 2);
                    }
                    else if (filter == 4)
                    {
                        predictor = PaethPredictor(left, up, upLeft);
                    }
                    else
                    {
                        return false;
                    }
                    out[x] = static_cast<uint8_t>(in[x] + predictor);
                }
            }
            const size_t pixelCount = static_cast<size_t>(width) * height;
            image.width = width;
            image.height = height;
            image.pixels.resize(pixelCount);
            for (size_t i = 0; i < pixelCount; ++i)
            {
                if (colorType == 6)
                {
                    image.pixels[i] = {unfiltered[i * 4], unfiltered[i * 4 + 1], unfiltered[i * 4 + 2],
                                       unfiltered[i * 4 + 3]};
                }
                else if (colorType == 2)
                {
                    image.pixels[i] = {unfiltered[i * 3], unfiltered[i * 3 + 1], unfiltered[i * 3 + 2], 255};
                }
                else if (colorType == 4)
                {
                    image.pixels[i] = {unfiltered[i * 2], unfiltered[i * 2], unfiltered[i * 2], unfiltered[i * 2 + 1]};
                }
                else if (colorType == 0)
                {
                    image.pixels[i] = {unfiltered[i], unfiltered[i], unfiltered[i], 255};
                }
                else
                {
                    const uint8_t index = unfiltered[i];
                    if (index >= palette.size())
                    {
                        return false;
                    }
                    image.pixels[i] = palette[index];
                }
            }
            return true;
        }
#endif

        bool DecodeRaster(Bytes data, bool bmp, Image& image)
        {
            uint32_t channels = 0;
            size_t pos = 0;
            bool top = false;
            bool right = false;
            bool rle = false;
            if (bmp)
            {
                if (data.size() < 54 || Read16(data, 0) != 0x4d42 || Read32(data, 14) < 40 || Read16(data, 26) != 1 ||
                    Read32(data, 30) != 0 || (Read16(data, 28) != 24 && Read16(data, 28) != 32))
                {
                    return false;
                }
                pos = Read32(data, 10);
                if (pos > data.size() || pos < 14ULL + Read32(data, 14))
                {
                    return false;
                }
                image.width = Read32(data, 18);
                image.height = Read32(data, 22);
                top = (image.height >> 31) != 0;
                if (top)
                {
                    image.height = 0U - image.height;
                }
                channels = Read16(data, 28) / 8;
            }
            else
            {
                if (data.size() < 18 || data[1] != 0 || (data[2] != 2 && data[2] != 10) ||
                    (data[16] != 24 && data[16] != 32) || (data[17] & 0xc0) != 0)
                {
                    return false;
                }
                pos = 18U + data[0];
                if (pos > data.size())
                {
                    return false;
                }
                image.width = Read16(data, 12);
                image.height = Read16(data, 14);
                top = (data[17] & 32) != 0;
                right = (data[17] & 16) != 0;
                rle = data[2] == 10;
                channels = static_cast<uint32_t>(data[16]) / 8;
            }
            const auto w = image.width;
            const auto h = image.height;
            if (!Valid(w, h))
            {
                return false;
            }
            const uint32_t pad = bmp ? ((4 - (w * channels) % 4) % 4) : 0;
            if (!rle && static_cast<uint64_t>(w * channels + pad) * h > data.size() - pos)
            {
                return false;
            }
            image.pixels.resize(static_cast<size_t>(w) * h);
            uint32_t i = 0;
            while (i < w * h)
            {
                if (pos >= data.size())
                {
                    return false;
                }
                const unsigned packet = rle ? data[pos++] : 0;
                const unsigned count = (packet & 127U) + 1U;
                if (count > w * h - i)
                {
                    return false;
                }
                Pixel pixel{};
                for (unsigned n = 0; n < count; ++n, ++i)
                {
                    if (n == 0 || (packet & 128U) == 0)
                    {
                        if (channels > data.size() - pos)
                        {
                            return false;
                        }
                        pixel = {data[pos + 2], data[pos + 1], data[pos],
                                 static_cast<uint8_t>((!bmp && channels == 4) ? data[pos + 3] : 255)};
                        pos += channels;
                    }
                    const auto x = right ? w - 1 - i % w : i % w;
                    const auto y = top ? i / w : h - 1 - i / w;
                    image.pixels[static_cast<size_t>(y) * w + x] = pixel;
                    if (i % w == w - 1)
                    {
                        pos += pad;
                    }
                }
            }
            return true;
        }

        // Radiance RGBE, canonical -Y +X orientation, flat pixels or per-channel scanline RLE.
        // BC UNORM stores linear RGB clipped at 1.0. Use integer scaling to avoid libm differences.
        bool DecodeHdr(Bytes data, Image& image)
        {
            std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
            const auto end = text.find("\n\n");
            if (!text.starts_with("#?RADIANCE\n") || end == std::string_view::npos ||
                text.substr(0, end).find("FORMAT=32-bit_rle_rgbe") == std::string_view::npos)
            {
                return false;
            }
            text.remove_prefix(end + 2);
            if (!text.starts_with("-Y "))
            {
                return false;
            }
            const auto* limit = text.data() + text.size();
            auto y = std::from_chars(text.data() + 3, limit, image.height);
            if (y.ec != std::errc{} || limit - y.ptr < 4 || std::string_view(y.ptr, 4) != " +X ")
            {
                return false;
            }
            auto x = std::from_chars(y.ptr + 4, limit, image.width);
            if (x.ec != std::errc{} || x.ptr == limit || *x.ptr != '\n' || !Valid(image.width, image.height))
            {
                return false;
            }
            data = data.last(static_cast<size_t>(limit - x.ptr - 1));
            const auto w = image.width;
            image.pixels.resize(static_cast<size_t>(w) * image.height);
            for (uint32_t row = 0; row < image.height; ++row)
            {
                auto* line = image.pixels.data() + static_cast<size_t>(row) * w;
                if (data.size() < 4)
                {
                    return false;
                }
                if (w >= 8 && data[0] == 2 && data[1] == 2 && (data[2] & 128U) == 0)
                {
                    if (256U * data[2] + data[3] != w)
                    {
                        return false;
                    }
                    data = data.subspan(4);
                    for (unsigned c = 0; c < 4; ++c)
                    {
                        for (unsigned i = 0; i < w;)
                        {
                            if (data.empty())
                            {
                                return false;
                            }
                            const unsigned run = data[0];
                            const unsigned count = run > 128 ? run - 128 : run;
                            const unsigned used = run > 128 ? 1 : count;
                            if (count == 0 || count > w - i || data.size() <= used)
                            {
                                return false;
                            }
                            for (unsigned n = 0; n < count; ++n)
                            {
                                line[i++][c] = data[1 + (run > 128 ? 0 : n)];
                            }
                            data = data.subspan(used + 1);
                        }
                    }
                }
                else
                {
                    if (data.size() < static_cast<size_t>(4) * w)
                    {
                        return false;
                    }
                    std::memcpy(line, data.data(), static_cast<size_t>(4) * w);
                    data = data.subspan(static_cast<size_t>(4) * w);
                }
                for (unsigned i = 0; i < w; ++i)
                {
                    auto& p = line[i];
                    const int shift = std::clamp(136 - static_cast<int>(p[3]), 0, 17);
                    for (unsigned c = 0; c < 3; ++c)
                    {
                        p[c] = static_cast<uint8_t>(std::min(255, (p[c] * 255 + ((1 << shift) / 2)) >> shift));
                    }
                    p[3] = 255;
                }
            }
            return true;
        }
    } // namespace

    bool DecodeImage(Bytes data, std::string_view filename, Image& image)
    {
        if (data.empty() || data.size() > 256ULL * 1024 * 1024)
        {
            return false;
        }
        const auto dot = filename.find_last_of('.');
        std::string ext(dot == std::string_view::npos ? std::string_view{} : filename.substr(dot + 1));
        for (char& c : ext)
        {
            if (c >= 'A' && c <= 'Z')
            {
                c = static_cast<char>(c + 32);
            }
        }
        if (ext == "rgba" || ext == "raw")
        {
            if (data.size() < 12 || std::memcmp(data.data(), "RGBA", 4) != 0)
            {
                return false;
            }
            image.width = Read32(data, 4);
            image.height = Read32(data, 8);
            if (!Valid(image.width, image.height) ||
                data.size() - 12 != static_cast<uint64_t>(image.width) * image.height * 4)
            {
                return false;
            }
            image.pixels.resize(static_cast<size_t>(image.width) * image.height);
            std::memcpy(image.pixels.data(), data.data() + 12, data.size() - 12);
            return true;
        }
        if (ext == "png")
        {
            return data.size() >= 45 && std::memcmp(data.data(), "\x89PNG\r\n\x1a\n", 8) == 0 &&
                   std::memcmp(data.data() + data.size() - 8, "IEND\xae\x42\x60\x82", 8) == 0 && DecodePng(data, image);
        }
        if (ext == "hdr")
        {
            return DecodeHdr(data, image);
        }
        return (ext == "bmp" || ext == "tga") && DecodeRaster(data, ext == "bmp", image);
    }
} // namespace Spark::AssetPipeline::Detail
