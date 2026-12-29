#include "TestFramework.h"

#include "Graphics/2D/SpriteBatch.h"
#include "Graphics/DDGIProbeSystem.h"
#include "Graphics/GPUClusterCulling.h"
#include "Graphics/Neural/NeuralInference.h"
#include "Graphics/Neural/NeuralPostProcessing.h"
#include "Graphics/Neural/NeuralRadianceCache.h"
#include "Graphics/Neural/NeuralTextureCompressor.h"
#include "Graphics/Neural/NeuralTypes.h"
#include "Graphics/RenderGraph/TransientResourcePool.h"
#include "Graphics/RHI/NullRHIDevice.h"
#include "Graphics/ShaderDiskCache.h"
#include "Graphics/ShaderGraph/ShaderGraphCompiler.h"
#include "Graphics/TextureCompressor.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

#ifdef SPARK_PLATFORM_WINDOWS
#include <d3dcompiler.h>
#endif

using namespace Spark::Graphics;
using namespace Spark::Graphics::Neural;

namespace
{
    struct NtexFile
    {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("wave2-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".ntex");
        NTEXHeader header;

        NtexFile()
        {
            header.width = header.height = header.blockSize = 4;
            header.blocksX = header.blocksY = header.totalBlocks = 1;
            header.hiddenLayers = header.neuronsPerLayer = 1;
            header.positionalFrequencies = 0;
            header.inputSize = 2;
            header.weightsPerBlock = 11;
        }

        ~NtexFile()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }

        bool CanLoad(size_t floats = 11) const
        {
            std::ofstream stream(path, std::ios::binary);
            stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
            const std::array<float, 11> weights{};
            stream.write(reinterpret_cast<const char*>(weights.data()), floats * sizeof(float));
            stream.close();
            EXPECT_TRUE(stream.good());
            return !NeuralTextureCompressor{}.LoadNTEX(path.string()).blockWeights.empty();
        }
    };

    void CheckBlocks(TextureCompressionFormat format, size_t blockBytes)
    {
        // Partial right and bottom blocks exercise clamping and row pitch in both directions.
        std::array<uint8_t, 5 * 7 * 4> rgba{};
        for (size_t i = 0; i < rgba.size(); i += 4)
        {
            rgba[i] = (i / 4) % 5 == 4 ? 8 : 248;
            rgba[i + 1] = 64;
            rgba[i + 2] = 16;
            rgba[i + 3] = i < 80 ? 30 : 212;
        }
        auto& codec = TextureCompressor::GetInstance();
        CompressionOptions opts;
        opts.format = format;
        opts.generateMipmaps = false;
        auto tex = codec.Compress(rgba.data(), 5, 7, opts);
        ASSERT_EQ(tex.mipData.size(), size_t{1});
        ASSERT_EQ(tex.mipData[0].size(), 4 * blockBytes);
        const auto decoded = codec.Decompress(tex);
        ASSERT_EQ(decoded.size(), rgba.size());
        for (size_t i = 0; i < decoded.size(); i += 4)
        {
            EXPECT_TRUE(std::abs(decoded[i] - rgba[i]) <= 7);
            if (format != TextureCompressionFormat::BC4)
                EXPECT_TRUE(std::abs(decoded[i + 1] - rgba[i + 1]) <= 3);
            if (format == TextureCompressionFormat::BC3 || format == TextureCompressionFormat::BC7)
                EXPECT_TRUE(std::abs(decoded[i + 3] - rgba[i + 3]) <= 1);
            else
                EXPECT_EQ(decoded[i + 3], 255);
        }
        tex.mipData[0].pop_back();
        EXPECT_TRUE(codec.Decompress(tex).empty());
    }

    ShaderGraphInput ScalarGraph()
    {
        ShaderGraphInput graph;
        graph.nodes.resize(2);
        graph.nodes[0].id = 1;
        graph.nodes[0].type = ShaderNodeType::ConstantFloat;
        graph.nodes[0].inputs.resize(1);
        graph.nodes[0].inputs[0].defaultValue[0] = 0.4f;
        graph.nodes[1].id = graph.surfaceOutputNodeID = 2;
        graph.nodes[1].type = ShaderNodeType::SurfaceOutput;
        graph.connections = {{1, 0, 2, 0}, {1, 0, 2, 2}, {1, 0, 2, 4}};
        return graph;
    }

    void CheckPixelShader(const ShaderGraphOutput& output)
    {
        ASSERT_TRUE(output.success);
        EXPECT_TRUE(output.pixelShader.find("node1_out0.xyz") == std::string::npos);
#ifdef SPARK_PLATFORM_WINDOWS
        Microsoft::WRL::ComPtr<ID3DBlob> binary, errors;
        const HRESULT hr = D3DCompile(output.pixelShader.data(), output.pixelShader.size(), nullptr, nullptr, nullptr,
                                      "main", "ps_5_0", 0, 0, binary.GetAddressOf(), errors.GetAddressOf());
        if (FAILED(hr) && errors)
            std::cerr << static_cast<const char*>(errors->GetBufferPointer());
        EXPECT_TRUE(SUCCEEDED(hr));
#endif
    }
} // namespace

TEST(Wave2Gfx_NtexInvalidShape)
{
    NtexFile file;
    ASSERT_TRUE(file.CanLoad());
    const auto valid = file.header;
    for (auto field : {&NTEXHeader::blockSize, &NTEXHeader::hiddenLayers, &NTEXHeader::neuronsPerLayer,
                       &NTEXHeader::weightsPerBlock, &NTEXHeader::inputSize, &NTEXHeader::blocksY})
    {
        file.header = valid;
        file.header.*field = 0;
        EXPECT_FALSE(file.CanLoad());
        file.header.*field = UINT32_MAX;
        EXPECT_FALSE(file.CanLoad());
    }
}

TEST(Wave2Gfx_NtexOverflowAndTruncatedPayload)
{
    NtexFile file;
    EXPECT_FALSE(file.CanLoad(10));
    file.header.width = 16385;
    EXPECT_FALSE(file.CanLoad());
    file.header.width = 4;
    file.header.blocksX = file.header.blocksY = UINT32_MAX;
    EXPECT_FALSE(file.CanLoad());
    file.header.blocksX = file.header.blocksY = 1;
    file.header.positionalFrequencies = 1u << 30;
    EXPECT_FALSE(file.CanLoad());
}

TEST(Wave2Gfx_NtexInvalidInMemoryBlock)
{
    NeuralTextureCompressor codec;
    NTCOptions options;
    options.blockSize = 0;
    const uint8_t pixel[4]{};
    EXPECT_TRUE(codec.Compress(pixel, 1, 1, options).blockWeights.empty());
    NeuralCompressedTexture tex;
    tex.header = NtexFile{}.header;
    tex.blockWeights.resize(1);
    EXPECT_TRUE(codec.DecompressCPU(tex).empty());
}

TEST(Wave2Gfx_BC1)
{
    CheckBlocks(TextureCompressionFormat::BC1, 8);
}

TEST(Wave2Gfx_BC3)
{
    CheckBlocks(TextureCompressionFormat::BC3, 16);
}

TEST(Wave2Gfx_BC4)
{
    CheckBlocks(TextureCompressionFormat::BC4, 8);
}

TEST(Wave2Gfx_BC5)
{
    CheckBlocks(TextureCompressionFormat::BC5, 16);
}

TEST(Wave2Gfx_BC7Mode6)
{
    CheckBlocks(TextureCompressionFormat::BC7, 16);
}

TEST(Wave2Gfx_UnsupportedFormatsAndMipShift)
{
    auto& codec = TextureCompressor::GetInstance();
    const uint8_t pixel[4]{};
    CompressionOptions opts;
    opts.format = TextureCompressionFormat::Neural;
    EXPECT_TRUE(codec.Compress(pixel, 1, 1, opts).mipData.empty());
    opts.format = TextureCompressionFormat::ASTC_4x4;
    EXPECT_TRUE(codec.Compress(pixel, 1, 1, opts).mipData.empty());
    CompressedTexture tex;
    tex.width = tex.height = 1;
    tex.format = TextureCompressionFormat::BC7;
    tex.mipLevels = 33;
    tex.mipData.resize(33, std::vector<uint8_t>(16));
    EXPECT_TRUE(codec.Decompress(tex, 32).empty());
    EXPECT_TRUE(codec.Decompress(tex, 0).empty());
}

TEST(Wave2Gfx_NeuralCBRegisterLayout)
{
    EXPECT_EQ(alignof(NeuralInferenceCB), size_t{16});
    EXPECT_EQ(sizeof(NeuralInferenceCB), size_t{144});
    EXPECT_EQ(offsetof(NeuralInferenceCB, layerInputSizes), size_t{16});
    EXPECT_EQ(offsetof(NeuralInferenceCB, layerOutputSizes), size_t{48});
    EXPECT_EQ(offsetof(NeuralInferenceCB, layerActivations), size_t{80});
    EXPECT_EQ(offsetof(NeuralInferenceCB, layerWeightOffsets), size_t{112});
}

TEST(Wave2Gfx_DenoiserRejectsShortGuides)
{
    NeuralDenoiser denoiser;
    ASSERT_TRUE(denoiser.Initialize({}));
    float rgb[12]{};
    denoiser.SetColorInput({rgb, 2, 2});
    denoiser.SetAlbedoGuide({rgb, 1, 2});
    EXPECT_FALSE(denoiser.Execute());
    denoiser.SetAlbedoGuide({rgb, 2, 2});
    denoiser.SetNormalGuide({rgb, 2, 2, 3, 4});
    EXPECT_FALSE(denoiser.Execute());
    denoiser.SetNormalGuide({rgb, 2, 2});
    EXPECT_TRUE(denoiser.Execute());
    denoiser.Shutdown();
}

TEST(Wave2Gfx_RadianceGridContinuousAcrossCellBoundary)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = 0;
    EXPECT_FALSE(cache.Initialize(config));
    config.hashTableSize = 257;
    config.minResolution = config.maxResolution = 1.f;
    config.mlpHiddenLayers = 1;
    config.mlpHiddenSize = 16;
    ASSERT_TRUE(cache.Initialize(config));
    const RadianceSample sample{{1, 1, 1}, {0, 1, 0}, {1, 0, 0}};
    for (int i = 0; i < 8; ++i)
        cache.Update(&sample, 1, 0.016f);
    const float positions[] = {0, 0, 0, 0.99999f, 0.99999f, 0.99999f, 1, 1, 1, 1.00001f, 1.00001f, 1.00001f};
    const float directions[] = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
    float batch[12]{};
    cache.QueryBatchCPU(positions, directions, batch, 4);
    EXPECT_TRUE(std::abs(batch[0] - batch[6]) > 1.e-6f);
    for (int i = 1; i < 4; ++i)
    {
        float single[3]{};
        cache.QueryCPU(positions + i * 3, sample.direction, single);
        EXPECT_TRUE(std::abs(batch[i * 3] - single[0]) < 1.e-6f);
        EXPECT_TRUE(std::abs(single[0] - batch[6]) < 1.e-5f);
    }
    const float invalid[] = {std::numeric_limits<float>::infinity(), -1.e35f, std::numeric_limits<float>::quiet_NaN()};
    cache.QueryCPU(invalid, sample.direction, batch);
    EXPECT_TRUE(std::isfinite(batch[0]));
    cache.Shutdown();
}

TEST(Wave2Gfx_DDGIFrontFaceContributesOnce)
{
    DDGIProbeSystem probes;
    DDGISettings settings;
    settings.countX = settings.countY = settings.countZ = 1;
    settings.hysteresis = 0;
    ASSERT_TRUE(probes.Initialize(settings));
    // The one-ray Fibonacci pattern points along +X.
    DDGIRayResult hit{1, 1, 0, 0, -1, 0, 0};
    probes.UpdateProbe(0, 0, 0, &hit, 1);
    const float front = probes.QueryIrradiance(0, 0, 0, 1, 0, 0).r;
    EXPECT_TRUE(front > 0.f);
    hit.hitNormalX = -0.5f;
    hit.hitNormalZ = std::sqrt(0.75f);
    probes.UpdateProbe(0, 0, 0, &hit, 1);
    EXPECT_TRUE(std::abs(probes.QueryIrradiance(0, 0, 0, 1, 0, 0).r - front) < 1.e-5f);
    hit.hitNormalX = 1;
    probes.UpdateProbe(0, 0, 0, &hit, 1);
    EXPECT_EQ(probes.QueryIrradiance(0, 0, 0, 1, 0, 0).r, 0.f);
    probes.Shutdown();
}

TEST(Wave2Gfx_ScalarSurfaceGGXAndUpwardLight)
{
    const auto output = ShaderGraphCompiler::Compile(ScalarGraph());
    CheckPixelShader(output);
    const auto& ps = output.pixelShader;
    EXPECT_TRUE(ps.find("float3 baseColor = float3(node1_out0, node1_out0, node1_out0)") != std::string::npos);
    EXPECT_TRUE(ps.find("roughness * roughness") != std::string::npos);
    EXPECT_TRUE(ps.find("float D = alpha2") != std::string::npos);
    EXPECT_TRUE(ps.find("float3 N = normalize(input.Normal)") != std::string::npos);
    EXPECT_TRUE(ps.find("normalize(float3(0.5, 0.7, -0.5))") != std::string::npos);
    EXPECT_TRUE(ps.find("max(dot(N, L), 0.0)") != std::string::npos);
}

TEST(Wave2Gfx_UnlitCommentAndNegativeDivide)
{
    auto graph = ScalarGraph();
    graph.materialName = "Mat*/\r\n#error injected\\";
    graph.surfaceOutputNodeID = 0;
    graph.unlitOutputNodeID = 2;
    graph.nodes[1].type = ShaderNodeType::UnlitOutput;
    ShaderNode divide;
    divide.id = 3;
    divide.type = ShaderNodeType::Divide;
    divide.inputs.resize(2);
    divide.inputs[1].defaultValue[0] = -2.f;
    graph.nodes.push_back(divide);
    graph.connections = {{1, 0, 3, 0}, {3, 0, 2, 1}, {1, 0, 2, 0}};
    const auto output = ShaderGraphCompiler::Compile(graph);
    CheckPixelShader(output);
    const auto& ps = output.pixelShader;
    EXPECT_TRUE(ps.find("*/") == std::string::npos);
    EXPECT_TRUE(ps.find("\n#error") == std::string::npos);
    EXPECT_TRUE(ps.find("b < 0.0 ? -1e-5 : 1e-5") != std::string::npos);
    EXPECT_TRUE(ps.find("/ SafeDivideDenominator(float4(-2.") != std::string::npos);
}

TEST(Wave2Gfx_DeepGraphAndCycle)
{
    ShaderGraphInput graph;
    constexpr uint32_t depth = 12000;
    graph.nodes.resize(depth);
    for (uint32_t i = 0; i < depth; ++i)
    {
        graph.nodes[i].id = i + 1;
        graph.nodes[i].type = i ? ShaderNodeType::Add : ShaderNodeType::ConstantFloat;
        if (i)
            graph.connections.push_back({i, 0, i + 1, 0});
    }
    graph.nodes.back().type = ShaderNodeType::UnlitOutput;
    graph.unlitOutputNodeID = depth;
    EXPECT_TRUE(ShaderGraphCompiler::Compile(graph).success);
    graph.connections.push_back({depth - 1, 0, 1, 0});
    EXPECT_FALSE(ShaderGraphCompiler::Compile(graph).success);
}

TEST(Wave2Gfx_SpriteSourceDimensionsAndTextureBatches)
{
    Spark::Graphics2D::SpriteBatch batch;
    batch.Begin();
    batch.DrawNineSlice("zero", {}, {100, 50}, 0, 32, 4, 4, 4, 4);
    batch.DrawNineSlice("zero", {}, {100, 50}, 32, 0, 4, 4, 4, 4);
    EXPECT_EQ(batch.GetSpriteCount(), size_t{0});
    batch.DrawNineSlice("", {}, {100, 50}, 32, 16, 4, 4, 4, 4);
    batch.DrawNineSlice("second", {}, {100, 50}, 32, 16, 4, 4, 4, 4);
    batch.End();
    ASSERT_EQ(batch.GetDrawCallCount(), size_t{2});
    ASSERT_EQ(batch.GetVertices().size(), size_t{108});
    EXPECT_EQ(batch.GetDrawCalls()[1].startVertex, 54u);
    bool foundCorner = false;
    for (const auto& vertex : batch.GetVertices())
    {
        EXPECT_TRUE(std::isfinite(vertex.texCoord.x) && std::isfinite(vertex.texCoord.y));
        foundCorner |= vertex.texCoord.x == 0.125f && vertex.texCoord.y == 0.25f;
    }
    EXPECT_TRUE(foundCorner);
}

TEST(Wave2Gfx_TransientPoolDoesNotAliasLiveHandles)
{
    auto& pool = TransientResourcePool::GetInstance();
    ASSERT_TRUE(pool.Initialize());
    Spark::RHI::RHIBufferDesc buffer{};
    buffer.size = 256;
    const auto first = pool.AcquireBuffer(buffer);
    const auto second = pool.AcquireBuffer(buffer);
    EXPECT_TRUE(first != 0 && first != second);
    EXPECT_TRUE(pool.GetBuffer(first) == nullptr);
    pool.ReleaseResource(first);
    EXPECT_EQ(pool.AcquireBuffer(buffer), first);
    Spark::RHI::RHITextureDesc texture{};
    texture.width = texture.height = 16;
    const auto tex = pool.AcquireTexture(texture);
    EXPECT_TRUE(tex != 0 && tex != first && tex != second);
    pool.ReleaseResource(tex);
    EXPECT_EQ(pool.AcquireTexture(texture), tex);
    pool.Shutdown();
}

TEST(Wave2Gfx_DiskKeyFieldBoundariesAndStage)
{
    ShaderSource a;
    a.hlslCode = "source";
    a.entryPoint = "main";
    a.defines = {"AB", "C"};
    auto b = a;
    b.defines = {"A", "BC"};
    const auto key = ShaderDiskCache::HashSourceForDisk(a, ShaderTarget::DXBC);
    EXPECT_TRUE(key != ShaderDiskCache::HashSourceForDisk(b, ShaderTarget::DXBC));
    b.hlslCode = "sourceA";
    b.defines = {"BC"};
    EXPECT_TRUE(key != ShaderDiskCache::HashSourceForDisk(b, ShaderTarget::DXBC));
    EXPECT_TRUE(key != ShaderDiskCache::HashSourceForDisk(a, ShaderTarget::SPIRV));
    a.stage = ShaderStage::Compute;
    EXPECT_TRUE(key != ShaderDiskCache::HashSourceForDisk(a, ShaderTarget::DXBC));
}

TEST(Wave2Gfx_TransientPoolReusesDeviceObjects)
{
    auto& device = Spark::RHI::NullRHIDevice::GetInstance();
    auto& pool = TransientResourcePool::GetInstance();
    const auto baseline = device.GetLiveResourceCount();
    ASSERT_TRUE(pool.Initialize(1, &device));
    Spark::RHI::RHITextureDesc texture{};
    texture.width = texture.height = 16;
    Spark::RHI::RHIBufferDesc buffer{};
    buffer.size = 256;
    const auto tex = pool.AcquireTexture(texture);
    const auto buf = pool.AcquireBuffer(buffer);
    auto* firstTexture = pool.GetTexture(tex);
    auto* firstBuffer = pool.GetBuffer(buf);
    EXPECT_TRUE(firstTexture != nullptr && firstBuffer != nullptr);
    EXPECT_TRUE(pool.GetTexture(pool.AcquireTexture(texture)) != firstTexture);
    EXPECT_TRUE(pool.GetBuffer(pool.AcquireBuffer(buffer)) != firstBuffer);
    pool.ReleaseResource(tex);
    pool.ReleaseResource(buf);
    EXPECT_TRUE(pool.GetTexture(pool.AcquireTexture(texture)) == firstTexture);
    EXPECT_TRUE(pool.GetBuffer(pool.AcquireBuffer(buffer)) == firstBuffer);
    pool.Shutdown();
    EXPECT_EQ(device.GetLiveResourceCount(), baseline);
}

TEST(Wave2Gfx_CpuRejectsOversizedPadding)
{
    CpuNeuralInference::Initialize();
    AlignedWeightLayout layout;
    layout.layerCount = 1;
    layout.layers[0].inputSize = layout.layers[0].outputSize = 1;
    layout.layers[0].paddedInputSize = kMaxNeuronsPerLayer + 8;
    layout.layers[0].biasOffset = layout.layers[0].paddedInputSize;
    layout.data.resize(layout.layers[0].biasOffset + 1);
    const float input = 1.f;
    float output = 42.f;
    CpuNeuralInference::EvaluateBatch(layout, &input, &output, 1);
    EXPECT_EQ(output, 42.f);
}

TEST(Wave2Gfx_DiskCacheReplacesOneCompleteEntry)
{
    const auto dir = std::filesystem::temp_directory_path() /
                     ("wave2-cache-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(std::filesystem::create_directory(dir));
    ShaderDiskCache cache;
    cache.Initialize(dir);
    ShaderSource source;
    source.hlslCode = "float4 main() : SV_TARGET { return 1; }";
    source.stage = ShaderStage::Pixel;
    source.entryPoint = "main";
    CompiledShaderBlob blob{};
    blob.success = true;
    blob.target = ShaderTarget::DXBC;
    blob.stage = source.stage;
    blob.bytecode = {1, 2, 3, 4};
    cache.Store(source, blob.target, blob);
    blob.bytecode = {9, 8};
    cache.Store(source, blob.target, blob);
    const auto result = cache.Lookup(source, blob.target);
    EXPECT_TRUE(result && result->bytecode == blob.bytecode);
    EXPECT_EQ(cache.GetEntryCount(), size_t{1});
    cache.Clear();
    cache.Shutdown();
    EXPECT_TRUE(std::filesystem::remove(dir));
}
