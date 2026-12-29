#include "TestFramework.h"
#include "Fixtures/ScopedUnboundedFileSize.h"

#include "Graphics/2D/SpriteBatch.h"
#include "Graphics/ConstantBufferRing.h"
#include "Graphics/FroxelVolumetricFog.h"
#include "Graphics/Neural/NeuralPostProcessing.h"
#include "Graphics/ShadowAtlas.h"
#include "Graphics/RHI/DeferredDeletionQueue.h"
#include "Graphics/RHI/NullRHIDevice.h"
#include "Graphics/ShaderDaemonBridge.h"
#include "Graphics/ShaderDiskCache.h"
#include "Graphics/ScreenSpaceEffects.h"
#include "Graphics/TextureCompressor.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "Graphics/Mesh.h"
#include "Graphics/RHI/D3D11/D3D11Device.h"
#include <d3dcompiler.h>
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <filesystem>
#include <fstream>

namespace
{
    using namespace Spark::Graphics;

    struct TestDirectory
    {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("spark-gfx-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        TestDirectory()
        {
            if (!std::filesystem::create_directory(path))
                throw std::runtime_error("Could not create a unique test directory");
        }

        ~TestDirectory()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    };

    void CheckRoundTrip(TextureCompressionFormat format, unsigned channels)
    {
        // Two distinct solid colors per 4x4 block, including partial blocks on both axes.
        std::array<uint8_t, 7 * 5 * 4> pixels{};
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            const bool bright = (i / 4) % 2 != 0;
            pixels[i] = bright ? 232 : 24;
            pixels[i + 1] = bright ? 188 : 60;
            pixels[i + 2] = bright ? 152 : 88;
            pixels[i + 3] = channels == 4 ? (bright ? 204 : 36) : 255;
        }
        CompressionOptions options;
        options.format = format;
        options.generateMipmaps = false;
        auto& codec = TextureCompressor::GetInstance();
        auto tex = codec.Compress(pixels.data(), 7, 5, options);
        ASSERT_EQ(tex.mipData.size(), size_t{1});
        const auto decoded = codec.Decompress(tex);
        ASSERT_EQ(decoded.size(), pixels.size());
        double squaredError = 0;
        for (size_t i = 0; i < decoded.size(); i += 4)
        {
            for (unsigned c = 0; c < channels; ++c)
            {
                const int delta = decoded[i + c] - pixels[i + c];
                squaredError += delta * delta;
            }
            if (channels < 4)
                EXPECT_EQ(decoded[i + 3], 255);
        }
        const double mse = squaredError / (7 * 5 * channels);
        EXPECT_TRUE(mse == 0 || 10 * std::log10(255.0 * 255.0 / mse) > 34.0);
        tex.mipData[0].pop_back();
        EXPECT_TRUE(codec.Decompress(tex).empty());
    }
} // namespace

TEST(Wave3GfxPolish_GenerationWrap)
{
    Spark::RHI::HandlePool<int, Spark::RHI::BufferTag, 1> pool;
    int resource = 42;
    auto handle = pool.Allocate(&resource);
    for (uint32_t i = 1; i <= 0x01000000; ++i)
    {
        if (!pool.Free(handle))
            break;
        handle = pool.Allocate(&resource);
        if (i == 0x00FFFFFF)
        {
            EXPECT_EQ(handle.GetGeneration(), 1u);
            EXPECT_TRUE(pool.Get(handle) == &resource);
        }
    }
    EXPECT_EQ(handle.GetGeneration(), 2u);
    EXPECT_TRUE(pool.Free(handle));
    EXPECT_EQ(pool.Count(), 0u);
}

TEST(Wave3GfxPolish_DeferredReentry)
{
    Spark::RHI::DeferredDeletionQueue queue(1);
    int calls = 0;
    queue.Enqueue(
        [&]
        {
            ++calls;
            queue.Enqueue([&] { ++calls; });
        });
    queue.ProcessQueue();
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(queue.GetCurrentFrame(), 1u);
    EXPECT_EQ(queue.GetPendingCount(), size_t{1});
    queue.ProcessQueue();
    EXPECT_EQ(calls, 2);
    queue.Enqueue([&] { queue.Enqueue([&] { ++calls; }); });
    queue.FlushAll();
    EXPECT_EQ(calls, 3);
    EXPECT_EQ(queue.GetPendingCount(), size_t{0});
}

TEST(Wave3GfxPolish_NineSliceBoundaries)
{
    Spark::Graphics2D::SpriteBatch batch;
    batch.Begin();
    batch.DrawNineSlice("ui", {}, {3, 2}, 0, 64, 8, 8, 8, 8);
    batch.DrawNineSlice("ui", {}, {3, 2}, 64, -1, 8, 8, 8, 8);
    batch.DrawNineSlice("ui", {}, {0, 2}, 64, 64, 8, 8, 8, 8);
    batch.DrawNineSlice("ui", {}, {3, -1}, 64, 64, 8, 8, 8, 8);
    EXPECT_EQ(batch.GetSpriteCount(), size_t{0});
    batch.DrawNineSlice("ui", {}, {3, 2}, 64, 64, 8, 16, 4, 8);
    batch.End();
    ASSERT_FALSE(batch.GetVertices().empty());
    for (const auto& v : batch.GetVertices())
    {
        EXPECT_TRUE(v.position.x >= 0 && v.position.x <= 3.00001f);
        EXPECT_TRUE(v.position.y >= 0 && v.position.y <= 2.00001f);
        EXPECT_TRUE(v.texCoord.x >= 0 && v.texCoord.x <= 1 && v.texCoord.y >= 0 && v.texCoord.y <= 1);
    }
}

TEST(Wave3GfxPolish_BatchTransitionsAndBlend)
{
    using namespace Spark::Graphics2D;
    SpriteBatch batch;
    batch.Begin(BlendMode::Additive);
    for (int i = 0; i < 3; ++i)
        batch.Draw(i == 1 ? "" : "ui", {}, {1, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}, 0, {}, false, false, i);
    batch.Draw("ui", {}, {1, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}, 0, {}, false, false, 3, BlendMode::Alpha);
    batch.End();
    const auto& calls = batch.GetDrawCalls();
    ASSERT_EQ(calls.size(), size_t{4});
    EXPECT_TRUE(calls[0].texturePath == "ui" && calls[1].texturePath.empty() && calls[2].texturePath == "ui");
    for (size_t i = 0; i < calls.size(); ++i)
    {
        EXPECT_EQ(calls[i].startVertex, i * 6);
        EXPECT_EQ(calls[i].vertexCount, 6u);
        EXPECT_TRUE(calls[i].blendMode == (i == 3 ? BlendMode::Alpha : BlendMode::Additive));
    }
}

TEST(Wave3GfxPolish_CacheKeyBoundaries)
{
    using namespace Spark::Graphics;
    ShaderSource a;
    a.shaderModel = "vs_5_";
    a.entryPoint = "0Main";
    auto b = a;
    b.shaderModel = "vs_5_0";
    b.entryPoint = "Main";
    auto key = [](const auto& s) { return ShaderDiskCache::HashSourceForDisk(s, ShaderTarget::DXBC); };
    EXPECT_TRUE(key(a) != key(b));
    b.entryPoint = a.entryPoint;
    EXPECT_TRUE(key(a) != key(b));
    a.defines = {"A", "BC"};
    b = a;
    b.defines = {"AB", "C"};
    EXPECT_TRUE(key(a) != key(b));
}

TEST(Wave3GfxPolish_CacheAtomicReplacement)
{
    using namespace Spark::Graphics;
    TestDirectory dir;
    ShaderDiskCache cache;
    cache.Initialize(dir.path);
    ShaderSource src;
    CompiledShaderBlob blob;
    blob.success = true;
    blob.bytecode = {1, 2, 3, 4};
    for (int pass = 0; pass < 2; ++pass)
    {
        cache.Store(src, ShaderTarget::DXBC, blob);
        ShaderDiskCache reader;
        reader.Initialize(dir.path);
        auto hit = reader.Lookup(src, ShaderTarget::DXBC);
        ASSERT_TRUE(hit.has_value());
        EXPECT_TRUE(hit->bytecode == blob.bytecode);
        EXPECT_EQ(reader.GetEntryCount(), size_t{1});
        for (const auto& entry : std::filesystem::directory_iterator(dir.path))
            EXPECT_TRUE(entry.path().extension() == ".blob");
        blob.bytecode = {5, 6};
    }
}

TEST(Wave3GfxPolish_CachePayloadCap)
{
    using namespace Spark::Graphics;
    const SparkTestFixtures::ScopedUnboundedFileSize fileSizeLimit;
    TestDirectory dir;
    ShaderDiskCache cache;
    cache.Initialize(dir.path);
    ShaderSource src;
    CompiledShaderBlob blob;
    blob.success = true;
    blob.bytecode.assign(kMaxShaderDaemonBytecodeBytes, 0x55);
    cache.Store(src, ShaderTarget::DXBC, blob);
    const auto hit = cache.Lookup(src, ShaderTarget::DXBC);
    ASSERT_TRUE(hit.has_value());
    EXPECT_TRUE(hit->bytecode == blob.bytecode);
    EXPECT_EQ(cache.GetDiskUsage(), blob.bytecode.size());
    const auto path = std::filesystem::directory_iterator(dir.path)->path();
    std::filesystem::resize_file(path, kMaxShaderDaemonBytecodeBytes);
    EXPECT_FALSE(cache.Lookup(src, ShaderTarget::DXBC).has_value());
    blob.bytecode.push_back(0);
    cache.Store(src, ShaderTarget::DXBC, blob);
    EXPECT_FALSE(cache.Lookup(src, ShaderTarget::DXBC).has_value());
}

TEST(Wave3GfxPolish_CacheRejectsCorruption)
{
    using namespace Spark::Graphics;
    TestDirectory dir;
    ShaderDiskCache cache;
    cache.Initialize(dir.path);
    ShaderSource src;
    CompiledShaderBlob blob;
    blob.success = true;
    blob.bytecode = {0x11, 0x22, 0x33, 0x44};
    for (auto offset : {0, 4, 8, 16, -1})
    {
        cache.Store(src, ShaderTarget::DXBC, blob);
        ASSERT_EQ(cache.GetEntryCount(), size_t{1});
        auto path = std::filesystem::directory_iterator(dir.path)->path();
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        const auto pos = offset < 0 ? std::filesystem::file_size(path) - 1 : static_cast<uintmax_t>(offset);
        file.seekg(static_cast<std::streamoff>(pos));
        const int original = file.get();
        ASSERT_TRUE(original != EOF);
        file.seekp(static_cast<std::streamoff>(pos));
        file.put(static_cast<char>(original ^ 1));
        file.close();
        ASSERT_TRUE(file.good());
        EXPECT_FALSE(cache.Lookup(src, ShaderTarget::DXBC).has_value());
    }
}

TEST(Wave3GfxPolish_BC1)
{
    CheckRoundTrip(Spark::Graphics::TextureCompressionFormat::BC1, 3);
}
TEST(Wave3GfxPolish_BC3)
{
    CheckRoundTrip(Spark::Graphics::TextureCompressionFormat::BC3, 4);
}
TEST(Wave3GfxPolish_BC4)
{
    CheckRoundTrip(Spark::Graphics::TextureCompressionFormat::BC4, 1);
}
TEST(Wave3GfxPolish_BC5)
{
    CheckRoundTrip(Spark::Graphics::TextureCompressionFormat::BC5, 2);
}
TEST(Wave3GfxPolish_BC7)
{
    CheckRoundTrip(Spark::Graphics::TextureCompressionFormat::BC7, 4);
}

TEST(Wave3GfxPolish_BC7AllModes)
{
    using namespace Spark::Graphics;
    // Reference RGBA8 digests from Pillow's independent DDS BC7 decoder, in mode order.
    struct Vector
    {
        std::array<uint8_t, 16> block;
        uint64_t digest;
    };
    constexpr Vector vectors[] = {
        {{0xa9, 0xd8, 0x11, 0x57, 0x3f, 0x79, 0x2c, 0x11, 0xa3, 0xbc, 0xef, 0x13, 0x71, 0x31, 0x7a, 0x6d},
         0xf0b8569e9baa8e68ULL},
        {{0x52, 0x85, 0x60, 0x8e, 0xf2, 0x88, 0xd5, 0x6f, 0x4e, 0xc1, 0x54, 0x49, 0x24, 0x91, 0x45, 0xd9},
         0x4155e10affb107f0ULL},
        {{0x64, 0xca, 0x74, 0xff, 0xc1, 0x59, 0xb5, 0x0c, 0x46, 0x74, 0xbf, 0x7f, 0x65, 0x3c, 0xf0, 0x27},
         0x7fb0312a91f95dffULL},
        {{0xc8, 0x08, 0x88, 0x83, 0x15, 0x2e, 0x0a, 0xeb, 0xf2, 0x15, 0x63, 0x21, 0x79, 0x25, 0x01, 0xe6},
         0x412ec6dcf12a3795ULL},
        {{0x70, 0x87, 0xd3, 0x8a, 0xbe, 0x30, 0xeb, 0x4c, 0xe0, 0x33, 0xb8, 0x7c, 0xd8, 0x15, 0xf0, 0xbf},
         0x3a051e32ef586a05ULL},
        {{0xe0, 0x77, 0x30, 0x93, 0xdc, 0xe1, 0x6c, 0x71, 0xda, 0xa2, 0xaf, 0x30, 0xa2, 0x5a, 0xa8, 0xbe},
         0x857831e11f2ae494ULL},
        {{0x40, 0x01, 0xaf, 0x36, 0x0a, 0xa0, 0x01, 0x9c, 0x57, 0x1f, 0xb6, 0xc6, 0x8f, 0xfd, 0x36, 0x24},
         0x759e089305a50ff6ULL},
        {{0x80, 0x45, 0x28, 0xb4, 0x93, 0xaa, 0x16, 0x64, 0xad, 0x2b, 0x46, 0x64, 0x18, 0xa2, 0xda, 0x9c},
         0x421f1d541f437778ULL},
    };
    CompressedTexture tex;
    tex.width = tex.height = 4;
    tex.format = TextureCompressionFormat::BC7;
    tex.mipLevels = 1;
    for (const auto& v : vectors)
    {
        tex.mipData = {std::vector<uint8_t>(v.block.begin(), v.block.end())};
        auto pixels = TextureCompressor::GetInstance().Decompress(tex);
        ASSERT_EQ(pixels.size(), size_t{64});
        uint64_t hash = 14695981039346656037ULL;
        for (uint8_t byte : pixels)
            hash = (hash ^ byte) * 1099511628211ULL;
        EXPECT_EQ(hash, v.digest);
    }
}

TEST(Wave3GfxPolish_InvalidMipAndFormat)
{
    using namespace Spark::Graphics;
    CompressedTexture tex;
    tex.width = tex.height = 4;
    tex.format = TextureCompressionFormat::BC1;
    tex.mipLevels = 33;
    tex.mipData.resize(33, std::vector<uint8_t>(8));
    auto& codec = TextureCompressor::GetInstance();
    EXPECT_TRUE(codec.Decompress(tex, 32).empty());
    EXPECT_TRUE(codec.Decompress(tex, UINT32_MAX).empty());
    tex.format = TextureCompressionFormat::ASTC_4x4;
    EXPECT_TRUE(codec.Decompress(tex).empty());
}

TEST(Wave3GfxPolish_NeuralGuideExtent)
{
    Spark::Graphics::Neural::NeuralDenoiser denoiser;
    ASSERT_TRUE(denoiser.Initialize({}));
    float color[48]{};
    float half[12]{};
    denoiser.SetColorInput({color, 4, 4, 3, 0, sizeof(color)});
    denoiser.SetAlbedoGuide({half, 2, 2, 3, 0, sizeof(half)});
    EXPECT_FALSE(denoiser.Execute());
    denoiser.SetAlbedoGuide({half, 4, 4, 3, 0, sizeof(half)});
    EXPECT_FALSE(denoiser.Execute());
    denoiser.SetAlbedoGuide({color, 4, 4, 3, 0, sizeof(color)});
    denoiser.SetNormalGuide({color, 4, 4, 3, 52, sizeof(color)});
    EXPECT_FALSE(denoiser.Execute());
    denoiser.SetNormalGuide({color, 4, 4, 3, 0, sizeof(color)});
    EXPECT_TRUE(denoiser.Execute());
    denoiser.Shutdown();
}

TEST(Wave3GfxPolish_NullFullscreenPipeline)
{
    Spark::RHI::NullRHIDevice device;
    ASSERT_TRUE(device.Initialize({}));
    Spark::RHI::RHIPipelineStateDesc desc;
    desc.inputLayout.elements.clear();
    auto pipeline = device.CreatePipelineState(desc, nullptr, nullptr);
    ASSERT_TRUE(pipeline != nullptr);
    EXPECT_TRUE(pipeline->IsValid());
    pipeline.reset();
    device.Shutdown();
}

TEST(Wave3GfxPolish_ScreenSpaceDimensions)
{
    using namespace Spark::Graphics;
    ScreenSpaceEffects effects;
    EXPECT_FALSE(effects.Initialize(0, 1));
    EXPECT_TRUE(SSAOKernel::GenerateKernel(-1).empty());
    EXPECT_TRUE(SSAOKernel::GenerateNoiseTexture(-1).empty());
    EXPECT_TRUE(SSAOKernel::GenerateNoiseTexture(INT32_MAX).empty());
    effects.GetSSAOSettings().noiseSize = INT32_MAX;
    EXPECT_FALSE(effects.Initialize(1, 1));
    effects.GetSSAOSettings().noiseSize = 1;
    ASSERT_TRUE(effects.Initialize(1, 1));
    effects.Shutdown();
}

TEST(Wave3GfxPolish_GridBounds)
{
    using namespace Spark::Graphics;
    FroxelFogSettings settings;
    settings.gridWidth = settings.gridHeight = 1u << 31;
    settings.gridDepth = 4;
    FroxelVolumetricFog fog;
    EXPECT_FALSE(fog.Initialize(settings));
    ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(1024, 256));
    ASSERT_TRUE(atlas.RequestTile(7, 1.0f, 257));
    ASSERT_TRUE(atlas.GetTile(7) != nullptr);
    EXPECT_EQ(atlas.GetTile(7)->size, 512u);
    ASSERT_TRUE(atlas.Initialize(1024, 256));
    EXPECT_TRUE(atlas.RequestTile(8, 1.0f, 1024));
    atlas.Shutdown();
}

#ifdef SPARK_PLATFORM_WINDOWS
namespace
{
    struct WarpDevice
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        bool Create()
        {
            return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                               device.GetAddressOf(), nullptr, context.GetAddressOf()));
        }
    };
} // namespace

TEST(Wave3GfxPolish_ConstantBufferRing)
{
    WarpDevice warp;
    ASSERT_TRUE(warp.Create());
    Spark::Graphics::ConstantBufferRing ring;
    EXPECT_FALSE(ring.Initialize(warp.device.Get(), UINT32_MAX));
    ASSERT_TRUE(ring.Initialize(warp.device.Get(), 1024));
    ASSERT_TRUE(ring.BeginFrame(warp.context.Get()));
    EXPECT_FALSE(ring.BeginFrame(warp.context.Get()));
    EXPECT_FALSE(ring.Allocate(0).IsValid());
    EXPECT_FALSE(ring.Allocate(UINT32_MAX).IsValid());
    EXPECT_FALSE(ring.Allocate(1025).IsValid());
    EXPECT_FALSE(ring.Allocate(4, 384).IsValid());
    const auto a = ring.Allocate(1);
    const auto b = ring.Allocate(257, 512);
    ASSERT_TRUE(a.IsValid() && b.IsValid());
    EXPECT_EQ(a.offset, 0u);
    EXPECT_EQ(a.size, 256u);
    EXPECT_EQ(b.offset, 512u);
    EXPECT_EQ(b.size, 512u);
    EXPECT_FALSE(ring.Allocate(1).IsValid());
    ComPtr<ID3D11DeviceContext1> context;
    ASSERT_TRUE(SUCCEEDED(warp.context.As(&context)));
    ring.BindVS(context.Get(), 0, a);
    EXPECT_FALSE(ring.IsFrameActive());
    EXPECT_FALSE(ring.Allocate(1).IsValid());
    ring.BindPS(context.Get(), 0, b);
    ring.EndFrame();
    EXPECT_EQ(ring.GetMetrics().peakUsageBytes, 1024u);
    ASSERT_TRUE(ring.BeginFrame(warp.context.Get()));
    ring.Shutdown();
    EXPECT_FALSE(ring.IsFrameActive());
}

TEST(Wave3GfxPolish_MeshEmptyAndPointOnly)
{
    TestDirectory dir;
    const auto path = dir.path / "mesh.obj";
    WarpDevice warp;
    ASSERT_TRUE(warp.Create());
    Mesh mesh;
    ASSERT_TRUE(SUCCEEDED(mesh.Initialize(warp.device.Get(), warp.context.Get())));
    for (const auto* obj : {"", "v 1 2 3\np 1\n"})
    {
        std::ofstream file(path);
        file << obj;
        file.close();
        ASSERT_TRUE(file.good());
        EXPECT_FALSE(mesh.LoadFromFile(path.wstring()));
        EXPECT_EQ(mesh.GetIndexCount(), 0u);
    }
}

TEST(Wave3GfxPolish_MeshWrappedRange)
{
    WarpDevice warp;
    ASSERT_TRUE(warp.Create());
    Mesh mesh;
    ASSERT_TRUE(SUCCEEDED(mesh.Initialize(warp.device.Get(), warp.context.Get())));
    ASSERT_TRUE(SUCCEEDED(mesh.CreateTriangle()));
    ASSERT_EQ(mesh.GetIndexCount(), 3u);
    warp.context->ClearState();
    mesh.RenderRange(warp.context.Get(), 0xFFFFFFF0u, 0x20u);
    // Also test a wrapped sum that lands inside the actual mesh.
    mesh.RenderRange(warp.context.Get(), 0xFFFFFFF0u, 0x12u);
    mesh.RenderRange(warp.context.Get(), 2, UINT32_MAX);
    ComPtr<ID3D11Buffer> index;
    DXGI_FORMAT format{};
    UINT offset = 0;
    warp.context->IAGetIndexBuffer(index.GetAddressOf(), &format, &offset);
    EXPECT_TRUE(index == nullptr);
}

TEST(Wave3GfxPolish_D3D11FullscreenPipeline)
{
    using namespace Spark::RHI;
    WarpDevice warp;
    ASSERT_TRUE(warp.Create());
    constexpr char shader[] = "float4 main(uint id : SV_VertexID) : SV_Position {"
                              "return float4(float2((id << 1) & 2, id & 2) * 2 - 1, 0, 1); }";
    ComPtr<ID3DBlob> code;
    ASSERT_TRUE(SUCCEEDED(D3DCompile(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0,
                                     code.GetAddressOf(), nullptr)));
    std::unique_ptr<D3D11::D3D11PipelineState> pipeline;
    {
        ComPtr<ID3D11VertexShader> vs;
        ASSERT_TRUE(SUCCEEDED(warp.device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                              vs.GetAddressOf())));
        RHIShaderDesc desc;
        desc.stage = RHIShaderStage::Vertex;
        D3D11::D3D11Shader vertex(desc, vs, code);
        RHIPipelineStateDesc pso;
        pso.inputLayout.elements.clear();
        pso.numRenderTargets = 0;
        pipeline =
            std::make_unique<D3D11::D3D11PipelineState>(pso, nullptr, nullptr, nullptr, nullptr, &vertex, nullptr);
    }
    ASSERT_TRUE(pipeline->IsValid());
    EXPECT_TRUE(pipeline->GetInputLayout() == nullptr);
    EXPECT_TRUE(pipeline->GetPixelShader() == nullptr);
    ComPtr<ID3D11Device> owner;
    pipeline->GetVertexShader()->GetDevice(owner.GetAddressOf());
    EXPECT_TRUE(owner.Get() == warp.device.Get());
}

TEST(Wave3GfxPolish_ParticlePairCoverage)
{
    WarpDevice warp;
    ASSERT_TRUE(warp.Create());
    const auto file = std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Shaders/HLSL/Compute/ParticleBitonicSort.hlsl";
    ComPtr<ID3D11ComputeShader> sort, merge;
    auto compile = [&](const char* entry, ComPtr<ID3D11ComputeShader>& shader)
    {
        ComPtr<ID3DBlob> code;
        return SUCCEEDED(D3DCompileFromFile(file.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, "cs_5_0",
                                            0, 0, code.GetAddressOf(), nullptr)) &&
               SUCCEEDED(warp.device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                          shader.GetAddressOf()));
    };
    ASSERT_TRUE(compile("CSBitonicSort", sort));
    ASSERT_TRUE(compile("CSBitonicMerge", merge));

    // Two full groups, including the merge across their boundary. Every depth is unique.
    constexpr UINT count = 2048;
    std::vector<std::array<float, 16>> particles(count);
    std::vector<UINT> indices(count);
    for (UINT i = 0; i < count; ++i)
    {
        particles[i][2] = static_cast<float>(i);
        indices[i] = (i * 157 + 39) % count;
    }
    auto makeBuffer = [&](UINT bytes, UINT bind, UINT stride, const void* initial, ComPtr<ID3D11Buffer>& buffer)
    {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = bytes;
        desc.BindFlags = bind;
        desc.StructureByteStride = stride;
        desc.MiscFlags = stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
        D3D11_SUBRESOURCE_DATA data{initial};
        return SUCCEEDED(warp.device->CreateBuffer(&desc, initial ? &data : nullptr, buffer.GetAddressOf()));
    };
    ComPtr<ID3D11Buffer> source, keys, alive, args, cb;
    const UINT drawArgs[] = {6, count, 0, 0};
    ASSERT_TRUE(makeBuffer(count * 64, D3D11_BIND_SHADER_RESOURCE, 64, particles.data(), source));
    ASSERT_TRUE(makeBuffer(count * 4, D3D11_BIND_UNORDERED_ACCESS, 4, nullptr, keys));
    ASSERT_TRUE(makeBuffer(count * 4, D3D11_BIND_UNORDERED_ACCESS, 4, indices.data(), alive));
    ASSERT_TRUE(makeBuffer(sizeof(drawArgs), D3D11_BIND_UNORDERED_ACCESS, 0, drawArgs, args));
    ASSERT_TRUE(makeBuffer(32, D3D11_BIND_CONSTANT_BUFFER, 0, nullptr, cb));
    ComPtr<ID3D11ShaderResourceView> srv;
    ASSERT_TRUE(SUCCEEDED(warp.device->CreateShaderResourceView(source.Get(), nullptr, srv.GetAddressOf())));
    ComPtr<ID3D11UnorderedAccessView> keyView, aliveView, argView;
    ASSERT_TRUE(SUCCEEDED(warp.device->CreateUnorderedAccessView(keys.Get(), nullptr, keyView.GetAddressOf())));
    ASSERT_TRUE(SUCCEEDED(warp.device->CreateUnorderedAccessView(alive.Get(), nullptr, aliveView.GetAddressOf())));
    D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R32_UINT;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = 4;
    ASSERT_TRUE(SUCCEEDED(warp.device->CreateUnorderedAccessView(args.Get(), &view, argView.GetAddressOf())));
    ID3D11UnorderedAccessView* views[] = {keyView.Get(), aliveView.Get(), argView.Get()};
    auto* context = warp.context.Get();
    context->CSSetUnorderedAccessViews(0, 3, views, nullptr);
    context->CSSetShaderResources(0, 1, srv.GetAddressOf());
    context->CSSetConstantBuffers(0, 1, cb.GetAddressOf());
    auto dispatch = [&](UINT level, UINT mask)
    {
        struct Constants
        {
            UINT level, mask, capacity, pad;
            float depth[4];
        };
        const Constants constants{level, mask, count, 0, {0, 0, 1, 0}};
        context->UpdateSubresource(cb.Get(), 0, nullptr, &constants, 0, 0);
        context->CSSetShader(level ? merge.Get() : sort.Get(), nullptr, 0);
        context->Dispatch(count / 1024, 1, 1);
    };
    dispatch(0, 0);
    for (UINT level = 2; level <= count; level *= 2)
        for (UINT mask = level / 2; mask; mask /= 2)
            dispatch(level, mask);
    context->ClearState();
    D3D11_BUFFER_DESC readback{};
    readback.ByteWidth = count * 4;
    readback.Usage = D3D11_USAGE_STAGING;
    readback.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;
    ASSERT_TRUE(SUCCEEDED(warp.device->CreateBuffer(&readback, nullptr, staging.GetAddressOf())));
    context->CopyResource(staging.Get(), alive.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
    std::memcpy(indices.data(), mapped.pData, readback.ByteWidth);
    context->Unmap(staging.Get(), 0);
    for (UINT i = 0; i < count; ++i)
        ASSERT_EQ(indices[i], count - 1 - i);
}

TEST(Wave3GfxPolish_StandaloneShaders)
{
    struct Shader
    {
        const char* file;
        const char* entry;
        const char* profile;
    };
    constexpr Shader shaders[] = {{"SparkEngine/Shaders/HLSL/StandardVertex.hlsl", "main", "vs_5_0"},
                                  {"SparkEngine/Shaders/HLSL/StandardPixel.hlsl", "main", "ps_5_0"},
                                  {"SparkEngine/Shaders/HLSL/StandardPixel.hlsl", "VSMain", "vs_5_0"},
                                  {"Shaders/HLSL/Compute/ParticleBitonicSort.hlsl", "CSBitonicSort", "cs_5_0"},
                                  {"Shaders/HLSL/Compute/ParticleBitonicSort.hlsl", "CSBitonicMerge", "cs_5_0"},
                                  {"Shaders/HLSL/Compute/HiZBuild.hlsl", "CSMain", "cs_5_0"},
                                  {"SparkEngine/Shaders/HLSL/ForwardPlus/LightCull.hlsl", "CSMain", "cs_5_0"},
                                  {"Shaders/HLSL/RayTracing/ProbeUpdate.hlsl", "CSUpdateProbes", "cs_5_0"},
                                  {"SparkEngine/Shaders/HLSL/SkyAtmosphere.hlsl", "VS_Sky", "vs_5_0"},
                                  {"SparkEngine/Shaders/HLSL/SkyAtmosphere.hlsl", "PS_Sky", "ps_5_0"},
                                  {"SparkEngine/Shaders/HLSL/Rim.hlsl", "PS_Rim", "ps_5_0"},
                                  {"Shaders/HLSL/Rim.hlsl", "PS_Rim", "ps_5_0"}};
    for (const auto& shader : shaders)
    {
        const auto path = std::filesystem::path(SPARK_TEST_SOURCE_DIR) / shader.file;
        ComPtr<ID3DBlob> binary, errors;
        const HRESULT hr =
            D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, shader.entry, shader.profile,
                               D3DCOMPILE_ENABLE_STRICTNESS, 0, binary.GetAddressOf(), errors.GetAddressOf());
        if (FAILED(hr))
            std::cerr << shader.file << " " << shader.entry << " "
                      << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "could not compile shader")
                      << '\n';
        EXPECT_TRUE(SUCCEEDED(hr) && binary && binary->GetBufferSize() > 0);
    }
}
#endif
