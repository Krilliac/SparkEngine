/**
 * @file AssetTypesWindowsMedia.cpp
 * @brief Windows/D3D11 texture/audio asset implementations (TextureAsset, AudioAsset) and AssetCache
 *
 * Contains the D3D11 texture creation, TGA/WAV loading, and Windows-specific
 * asset cache logic. Split from AssetTypesWindows.cpp, which keeps the
 * MeshAsset loaders. The Linux counterpart lives in AssetTypesLinuxMedia.cpp.
 */

#include "Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS

#include "AssetPipeline.h"
#include "Utils/Assert.h"
#include "Utils/LogMacros.h"
#include "../Utils/SparkConsole.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <new>
#include <string>
#include <system_error>
#include <vector>
#include <wincodec.h>
#include <memory>
#include <objbase.h>

#if SPARK_HAS_STB_IMAGE
#include <stb_image.h>
#endif

// ============================================================================
// TEXTURE ASSET IMPLEMENTATION (Windows / D3D11)
// ============================================================================

namespace
{
    constexpr uintmax_t kMaxEncodedTextureBytes = 256ull * 1024ull * 1024ull;
    constexpr uint64_t kMaxDecodedTextureBytes = 512ull * 1024ull * 1024ull;

    /// Decode an uncompressed 24/32-bpp TGA into RGBA8 pixels.
    ///
    /// Every header field is untrusted. Dimensions are capped at the D3D11
    /// Texture2D limit and the whole pixel payload must be present in the file
    /// before anything is allocated, so allocation is bounded by the file's own
    /// size (an 18-byte header used to demand ~32 GiB). Returns false for any
    /// malformed, truncated or oversized image; the caller falls back.
    bool DecodeUncompressedTGA(const std::string& path, uint32_t& width, uint32_t& height,
                               std::vector<uint32_t>& pixels)
    {
        std::error_code ec;
        const uintmax_t fileSize = std::filesystem::file_size(path, ec);
        if (ec || fileSize < 18)
        {
            return false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        uint8_t header[18];
        file.read(reinterpret_cast<char*>(header), 18);
        if (file.gcount() != 18)
        {
            return false;
        }

        const uint32_t w = static_cast<uint32_t>(header[12]) | (static_cast<uint32_t>(header[13]) << 8);
        const uint32_t h = static_cast<uint32_t>(header[14]) | (static_cast<uint32_t>(header[15]) << 8);
        const uint8_t bpp = header[16];
        const uint8_t imageType = header[2];
        constexpr uint32_t kMaxDimension = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        if (imageType != 2 || (bpp != 24 && bpp != 32) || w == 0 || h == 0 || w > kMaxDimension || h > kMaxDimension)
        {
            return false;
        }

        // Skip the image ID and any colour map (unused for true-colour images).
        const uint64_t colorMapLength = static_cast<uint64_t>(header[5]) | (static_cast<uint64_t>(header[6]) << 8);
        const uint64_t colorMapBytes =
            header[1] != 0 ? colorMapLength * ((static_cast<uint64_t>(header[7]) + 7) / 8) : 0;
        const uint64_t pixelOffset = 18ull + header[0] + colorMapBytes;

        const size_t bytesPerPixel = bpp / 8u;
        const size_t pixelCount = static_cast<size_t>(w) * h; // <= 16384^2, no overflow
        const size_t dataSize = pixelCount * bytesPerPixel;
        if (pixelOffset > fileSize || dataSize > fileSize - pixelOffset)
        {
            return false; // header claims more pixels than the file holds
        }

        file.seekg(static_cast<std::streamoff>(pixelOffset), std::ios::beg);
        std::vector<uint8_t> rawData(dataSize);
        file.read(reinterpret_cast<char*>(rawData.data()), static_cast<std::streamsize>(dataSize));
        if (!file || static_cast<size_t>(file.gcount()) != dataSize)
        {
            return false;
        }

        pixels.resize(pixelCount);
        for (size_t i = 0; i < pixelCount; ++i)
        {
            const uint32_t b = rawData[i * bytesPerPixel + 0];
            const uint32_t g = rawData[i * bytesPerPixel + 1];
            const uint32_t r = rawData[i * bytesPerPixel + 2];
            const uint32_t a = (bpp == 32) ? rawData[i * bytesPerPixel + 3] : 255u;
            pixels[i] = (a << 24) | (b << 16) | (g << 8) | r;
        }
        width = w;
        height = h;
        return true;
    }

#if SPARK_HAS_STB_IMAGE
    bool BoundedImageDimensions(uint32_t width, uint32_t height) noexcept
    {
        return width > 0 && height > 0 && width <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
               height <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
               static_cast<uint64_t>(width) * height * 4ull <= kMaxDecodedTextureBytes;
    }

    // Caller-thread COM reference only; no shared state or heap allocation.
    // Releases our successful initialization after all WIC objects are destroyed,
    // including exception exits. An existing STA is also usable by WIC.
    class ScopedImageCom
    {
      public:
        ScopedImageCom() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
        ~ScopedImageCom()
        {
            if (SUCCEEDED(m_result))
            {
                CoUninitialize();
            }
        }
        ScopedImageCom(const ScopedImageCom&) = delete;
        ScopedImageCom& operator=(const ScopedImageCom&) = delete;
        bool Ready() const noexcept { return SUCCEEDED(m_result) || m_result == RPC_E_CHANGED_MODE; }

      private:
        HRESULT m_result;
    };

    bool DecodeWicImage(std::vector<uint8_t>& bytes, uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels,
                        std::string& failureReason)
    {
        // The checked-in stb compatibility implementation only decodes BMP/TGA.
        // Use the same WIC COM APIs as GraphicsDeviceResourcesWindowsTextures.cpp
        // for PNG/JPEG, without adding a third-party decoder or a new link dependency.
        ScopedImageCom com;
        if (!com.Ready())
        {
            failureReason = "COM initialization failed for image decode";
            return false;
        }
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        HRESULT result =
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        Microsoft::WRL::ComPtr<IWICStream> stream;
        if (SUCCEEDED(result))
        {
            result = factory->CreateStream(&stream);
        }
        if (SUCCEEDED(result))
        {
            result = stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()));
        }
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        if (SUCCEEDED(result))
        {
            result = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        }
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (SUCCEEDED(result))
        {
            result = decoder->GetFrame(0, &frame);
        }
        UINT w = 0;
        UINT h = 0;
        if (SUCCEEDED(result))
        {
            result = frame->GetSize(&w, &h);
        }
        if (FAILED(result))
        {
            failureReason = "Windows Imaging Component could not read image metadata";
            return false;
        }
        // Check the frame before initializing a converter or allocating decoded pixels.
        if (!BoundedImageDimensions(w, h))
        {
            failureReason = "decoded dimensions exceed the bounded texture budget";
            return false;
        }
        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
        result = factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(result))
        {
            result = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                           0.0, WICBitmapPaletteTypeCustom);
        }
        if (SUCCEEDED(result))
        {
            pixels.resize(static_cast<size_t>(w) * h);
            // Windows RGBA8 bytes have the existing uint32_t ABGR representation.
            result = converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(pixels.size() * 4u),
                                           reinterpret_cast<BYTE*>(pixels.data()));
        }
        if (FAILED(result))
        {
            failureReason = "Windows Imaging Component could not decode RGBA pixels";
            return false;
        }
        width = w;
        height = h;
        return true;
    }

    bool DecodeStbImage(const std::string& path, uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels,
                        std::string& failureReason)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const auto end = file.tellg();
        if (!file || end <= 0 || static_cast<uintmax_t>(end) > kMaxEncodedTextureBytes)
        {
            failureReason = "image is unreadable, empty or exceeds the 256 MiB encoded limit";
            return false;
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(end));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file || static_cast<size_t>(file.gcount()) != bytes.size())
        {
            failureReason = "unable to read the bounded image bytes";
            return false;
        }
        int imageWidth = 0;
        int imageHeight = 0;
        int sourceChannels = 0;
        const int byteCount = static_cast<int>(bytes.size()); // encoded cap is below INT_MAX
        if (!stbi_info_from_memory(bytes.data(), byteCount, &imageWidth, &imageHeight, &sourceChannels))
        {
            return DecodeWicImage(bytes, width, height, pixels, failureReason);
        }
        if (imageWidth <= 0 || imageHeight <= 0 ||
            !BoundedImageDimensions(static_cast<uint32_t>(imageWidth), static_cast<uint32_t>(imageHeight)))
        {
            failureReason = "decoded dimensions exceed the bounded texture budget";
            return false;
        }
        const int metadataWidth = imageWidth;
        const int metadataHeight = imageHeight;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
            stbi_load_from_memory(bytes.data(), byteCount, &imageWidth, &imageHeight, &sourceChannels, STBI_rgb_alpha),
            &stbi_image_free);
        if (!decoded)
        {
            return DecodeWicImage(bytes, width, height, pixels, failureReason);
        }
        if (imageWidth != metadataWidth || imageHeight != metadataHeight)
        {
            failureReason = "decoded dimensions disagree with image metadata";
            return false;
        }
        pixels.resize(static_cast<size_t>(imageWidth) * static_cast<size_t>(imageHeight));
        std::memcpy(pixels.data(), decoded.get(), pixels.size() * sizeof(uint32_t));
        width = static_cast<uint32_t>(imageWidth);
        height = static_cast<uint32_t>(imageHeight);
        return true;
    }
#endif
} // namespace

HRESULT TextureAsset::Load(ID3D11Device* device)
{
    ASSERT(device);

    std::vector<uint32_t> pixelData;
    bool loadedFromFile = false;
    std::string fallbackReason = "file does not exist or has an unsupported extension";

    // Attempt to load from file (TGA format — simple, no external library needed)
    if (!m_path.empty() && std::filesystem::exists(m_path))
    {
        std::string ext = std::filesystem::path(m_path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        if (ext == ".tga")
        {
            uint32_t width = 0;
            uint32_t height = 0;
            try
            {
                loadedFromFile = DecodeUncompressedTGA(m_path, width, height, pixelData);
            }
            catch (const std::bad_alloc&)
            {
                // Bounded by the file size, but still refuse cleanly on a
                // memory-starved machine (LoadAsset has no handler on the
                // async loading thread).
                loadedFromFile = false;
            }

            if (loadedFromFile)
            {
                m_width = width;
                m_height = height;
                Spark::SimpleConsole::GetInstance().LogSuccess(
                    "Loaded TGA: " + m_path + " (" + std::to_string(m_width) + "x" + std::to_string(m_height) + ")");
            }
            else
            {
                pixelData.clear();
                fallbackReason = "TGA is unsupported, truncated or over the bounded dimensions";
                SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                               "TextureAsset: rejected TGA '%s' (unsupported, truncated or over %u px); using fallback",
                               m_path.c_str(), static_cast<unsigned>(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION));
            }
        }
        else if (ext != ".dds")
        {
#if SPARK_HAS_STB_IMAGE
            uint32_t width = 0;
            uint32_t height = 0;
            try
            {
                loadedFromFile = DecodeStbImage(m_path, width, height, pixelData, fallbackReason);
            }
            catch (const std::bad_alloc&)
            {
                loadedFromFile = false;
                fallbackReason = "decoded image exceeded available memory";
            }

            if (loadedFromFile)
            {
                m_width = width;
                m_height = height;
                Spark::SimpleConsole::GetInstance().LogSuccess(
                    "Loaded image: " + m_path + " (" + std::to_string(m_width) + "x" + std::to_string(m_height) + ")");
            }
#else
            fallbackReason = "stb_image support is unavailable in this build";
#endif
        }
        else if (ext == ".dds")
        {
            Spark::SimpleConsole::GetInstance().LogWarning("DDS loading requires DirectXTex — using fallback for: " +
                                                           m_path);
        }
    }

    // Fallback: 2x2 checkerboard
    if (!loadedFromFile)
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics, "TextureAsset: using 2x2 fallback for '%s': %s", m_path.c_str(),
                       fallbackReason.c_str());
        m_width = 2;
        m_height = 2;
        pixelData = {0xFFFFFFFF, 0xFF000000, 0xFF000000, 0xFFFFFFFF};
    }

    D3D11_TEXTURE2D_DESC texDesc = {};
    texDesc.Width = m_width;
    texDesc.Height = m_height;
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.Usage = D3D11_USAGE_DEFAULT;
    texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData = {};
    initData.pSysMem = pixelData.data();
    initData.SysMemPitch = m_width * 4;

    HRESULT hr = device->CreateTexture2D(&texDesc, &initData, &m_texture);
    if (FAILED(hr))
        return hr;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = texDesc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    hr = device->CreateShaderResourceView(m_texture.Get(), &srvDesc, &m_srv);
    if (FAILED(hr))
        return hr;

    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "TextureAsset loaded: %ux%u", m_width, m_height);
    m_loaded = true;
    return S_OK;
}

void TextureAsset::Unload()
{
    m_srv.Reset();
    m_texture.Reset();
    m_width = 0;
    m_height = 0;
    m_loaded = false;
}

size_t TextureAsset::GetMemoryUsage() const
{
    return static_cast<size_t>(m_width) * m_height * 4;
}

// ============================================================================
// AUDIO ASSET IMPLEMENTATION (Windows)
// ============================================================================

HRESULT AudioAsset::Load(ID3D11Device* /*device*/)
{
    bool loadedFromFile = false;

    if (!m_path.empty() && std::filesystem::exists(m_path))
    {
        std::string ext = std::filesystem::path(m_path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        if (ext == ".wav")
        {
            std::ifstream file(m_path, std::ios::binary);
            if (file.is_open())
            {
                file.seekg(0, std::ios::end);
                const std::streamoff fileEnd = file.tellg();
                file.seekg(0, std::ios::beg);

                char riff[4]{}, wave[4]{};
                uint32_t fileSize = 0;
                uint16_t audioFormat = 0, numChannels = 0, bitsPerSample = 0;
                uint32_t sampleRate = 0, byteRate = 0;
                uint16_t blockAlign = 0;

                file.read(riff, 4);
                file.read(reinterpret_cast<char*>(&fileSize), 4);
                file.read(wave, 4);

                if (file && std::string(riff, 4) == "RIFF" && std::string(wave, 4) == "WAVE")
                {
                    bool foundFmt = false, foundData = false;
                    while (file.good() && !(foundFmt && foundData))
                    {
                        char chunkId[4]{};
                        uint32_t chunkSize = 0;
                        file.read(chunkId, 4);
                        if (file.gcount() != 4)
                            break;
                        file.read(reinterpret_cast<char*>(&chunkSize), 4);
                        if (file.gcount() != 4)
                            break;
                        const std::streamoff start = file.tellg();
                        if (start < 0 || start > fileEnd || chunkSize > fileEnd - start)
                            break;
                        std::string id(chunkId, 4);

                        if (id == "fmt ")
                        {
                            if (chunkSize < 16)
                                break;
                            file.read(reinterpret_cast<char*>(&audioFormat), 2);
                            file.read(reinterpret_cast<char*>(&numChannels), 2);
                            file.read(reinterpret_cast<char*>(&sampleRate), 4);
                            file.read(reinterpret_cast<char*>(&byteRate), 4);
                            file.read(reinterpret_cast<char*>(&blockAlign), 2);
                            file.read(reinterpret_cast<char*>(&bitsPerSample), 2);
                            if (!file)
                                break;
                            if (chunkSize > 16)
                                file.seekg(chunkSize - 16, std::ios::cur);
                            foundFmt = true;
                        }
                        else if (id == "data")
                        {
                            constexpr uint32_t maxDataBytes = 256u * 1024u * 1024u;
                            if (chunkSize == 0 || chunkSize > maxDataBytes)
                                break;
                            const size_t dataSize = chunkSize;
                            m_audioData.resize(dataSize);
                            file.read(reinterpret_cast<char*>(m_audioData.data()),
                                      static_cast<std::streamsize>(dataSize));
                            if (static_cast<size_t>(file.gcount()) != dataSize)
                                break;
                            foundData = true;
                        }
                        else
                        {
                            file.seekg(chunkSize, std::ios::cur);
                        }
                        if (chunkSize % 2 != 0)
                            file.seekg(1, std::ios::cur); // RIFF chunks are word-aligned.
                    }

                    if (foundFmt && foundData && audioFormat == 1)
                    {
                        m_sampleRate = sampleRate;
                        m_channels = numChannels;
                        m_bitsPerSample = bitsPerSample;
                        loadedFromFile = true;
                        Spark::SimpleConsole::GetInstance().LogSuccess(
                            "Loaded WAV: " + m_path + " (" + std::to_string(m_sampleRate) + " Hz, " +
                            std::to_string(m_channels) + " ch, " + std::to_string(m_bitsPerSample) + " bit)");
                    }
                }
            }
        }
    }

    // Fallback: 1 second of silence
    if (!loadedFromFile)
    {
        m_sampleRate = 44100;
        m_channels = 2;
        m_bitsPerSample = 16;
        size_t dataSize = m_sampleRate * m_channels * (m_bitsPerSample / 8);
        m_audioData.assign(dataSize, 0);
    }

    m_loaded = true;
    return S_OK;
}

void AudioAsset::Unload()
{
    m_audioData.clear();
    m_sampleRate = 0;
    m_channels = 0;
    m_bitsPerSample = 0;
    m_loaded = false;
}

size_t AudioAsset::GetMemoryUsage() const
{
    return m_audioData.size();
}

// ============================================================================
// ASSET CACHE IMPLEMENTATION (Windows)
// ============================================================================

AssetCache::AssetCache(size_t maxMemoryMB) : m_maxMemory(maxMemoryMB * 1024 * 1024)
{
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "AssetCache created with %zu MB budget", maxMemoryMB);
}

AssetCache::~AssetCache()
{
    Clear();
}

void AssetCache::SetMaxMemory(size_t maxMemoryMB)
{
    m_maxMemory = maxMemoryMB * 1024 * 1024;
}

size_t AssetCache::GetCurrentMemory() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return CurrentMemoryLocked();
}

size_t AssetCache::CurrentMemoryLocked() const
{
    size_t totalMemory = 0;

    for (const auto& pair : m_cache)
    {
        if (pair.second.asset)
        {
            totalMemory += pair.second.asset->GetMemoryUsage();
        }
    }

    return totalMemory;
}

void AssetCache::AddAsset(std::shared_ptr<Asset> asset)
{
    if (!asset)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    CacheEntry entry;
    entry.asset = asset;
    entry.lastAccessed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count();
    entry.accessCount = 1;

    m_cache[asset->GetPath()] = entry;

    // Evict if over budget. m_mutex is held here, so this must not go through
    // the public GetCurrentMemory()/EvictLRU(): std::mutex is non-recursive and
    // MSVC's STL throws system_error(resource_deadlock_would_occur) on the
    // re-lock, which made every synchronous LoadAsset() that reached the cache
    // throw out of AssetPipeline. The empty check bounds the loop when a single
    // asset is larger than the whole budget.
    while (!m_cache.empty() && CurrentMemoryLocked() > m_maxMemory)
    {
        EvictLRULocked();
    }
}

std::shared_ptr<Asset> AssetCache::GetAsset(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_cache.find(path);
    if (it != m_cache.end())
    {
        it->second.lastAccessed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        it->second.accessCount++;

        m_hits++;
        return it->second.asset;
    }

    SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "AssetCache miss: '%s' (hits=%u, misses=%u)", path.c_str(), m_hits,
                    m_misses);
    m_misses++;
    return nullptr;
}

void AssetCache::RemoveAsset(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache.erase(path);
}

void AssetCache::EvictLRU()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    EvictLRULocked();
}

void AssetCache::EvictLRULocked()
{
    if (m_cache.empty())
        return;

    auto oldestIt = m_cache.begin();
    for (auto it = m_cache.begin(); it != m_cache.end(); ++it)
    {
        if (it->second.lastAccessed < oldestIt->second.lastAccessed)
        {
            oldestIt = it;
        }
    }

    m_cache.erase(oldestIt);
}

void AssetCache::Clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache.clear();
    m_hits = 0;
    m_misses = 0;
}

float AssetCache::GetHitRatio() const
{
    uint32_t total = m_hits + m_misses;
    return (total > 0) ? static_cast<float>(m_hits) / total : 0.0f;
}

#endif // SPARK_PLATFORM_WINDOWS
