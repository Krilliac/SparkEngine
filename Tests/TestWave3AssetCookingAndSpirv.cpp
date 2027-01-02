#include "TestFramework.h"
#include "SparkAssetPipelineCore/AssetCooker.h"
#include "../SparkBuild/src/ArchiveExtraction.h"
#include "../SparkBuild/src/Downloader.h"
#include "../SparkBuild/src/ProcessRunner.h"
#include "../SparkDaemon/src/AssetService.h"
#include "../SparkDaemon/src/ShaderService.h"
#include "../SparkDaemon/src/OrchestrationJournal.h"
#include "../SparkShaderCompiler/src/OfflineShaderCompiler.h"

#include <array>
#include <bit>
#include <chrono>
#include <fstream>
#include <set>
#include <stdexcept>

namespace
{
    namespace fs = std::filesystem;
    namespace Offline = SparkShaderCompiler::Offline;
    using namespace Spark::AssetPipeline;
    using namespace Spark::Daemon;
    using Bytes = std::vector<uint8_t>;

    struct Directory
    {
        fs::path path = fs::temp_directory_path() /
                        ("spark-wave3-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Directory()
        {
            if (!fs::create_directory(path))
                throw std::runtime_error("test directory collision");
        }
        ~Directory()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    };

    Bytes BytesOf(std::string_view text)
    {
        return {text.begin(), text.end()};
    }
    void Write(const fs::path& path, const Bytes& data)
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();
        ASSERT_TRUE(out.good());
    }
    std::string Read(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        ASSERT_TRUE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }
    uint32_t U32(const Bytes& data, size_t i)
    {
        return data.at(i) | (uint32_t(data.at(i + 1)) << 8) | (uint32_t(data.at(i + 2)) << 16) |
               (uint32_t(data.at(i + 3)) << 24);
    }
    Bytes ImageData()
    {
        Bytes src = {'R', 'G', 'B', 'A', 5, 0, 0, 0, 3, 0, 0, 0};
        for (unsigned y = 0; y < 3; ++y)
            for (unsigned x = 0; x < 5; ++x)
                src.insert(src.end(), {uint8_t(x * 50), uint8_t(y * 80), 0, 255});
        return src;
    }
    constexpr auto VertexSource = "float4 main(float4 p : POSITION) : SV_Position { return p; }";

    bool PutAsset(AssetService& service, const Bytes& blob)
    {
        PutAssetRequest request;
        request.key.path = "meshes/test.obj";
        request.key.platform = 1;
        request.blob = blob;
        const auto response =
            service.HandleMessage(uint16_t(AssetMessage::PutAssetRequest), EncodePutAssetRequest(request));
        return response && response->messageType == uint16_t(AssetMessage::PutAssetResponse);
    }
    bool PutShader(ShaderService& service, const Bytes& blob, uint64_t hash = 123)
    {
        PutCacheEntryRequest request;
        request.key = {hash, 1, 2};
        request.blob = blob;
        const auto response =
            service.HandleMessage(uint16_t(ShaderMessage::PutCacheEntryRequest), EncodePutCacheEntryRequest(request));
        return response && response->messageType == uint16_t(ShaderMessage::PutCacheEntryResponse);
    }
    GetCacheEntryResponse GetShader(ShaderService& service)
    {
        GetCacheEntryRequest request;
        request.key = {123, 1, 2};
        const auto response =
            service.HandleMessage(uint16_t(ShaderMessage::GetCacheEntryRequest), EncodeGetCacheEntryRequest(request));
        GetCacheEntryResponse value;
        ASSERT_TRUE(response && DecodeGetCacheEntryResponse(response->payload, value));
        return value;
    }
    fs::path FindBuiltShaderCompiler()
    {
        auto exe = Offline::FindCompiler("SparkShaderCompiler", "SPARK_SHADER_COMPILER_EXE");
        if (!exe.empty())
            return exe;
#ifdef _WIN32
        wchar_t modulePath[MAX_PATH] = {};
        const DWORD len = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH)
        {
            const fs::path sibling = fs::path(modulePath).parent_path() / "SparkShaderCompiler.exe";
            if (fs::is_regular_file(sibling))
                return sibling;
        }
        const fs::path cwdCandidate = fs::current_path() / "SparkShaderCompiler.exe";
#else
        std::error_code ec;
        const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
        if (!ec && !selfExe.empty())
        {
            const fs::path sibling = selfExe.parent_path() / "SparkShaderCompiler";
            if (fs::is_regular_file(sibling))
                return sibling;
        }
        const fs::path cwdCandidate = fs::current_path() / "SparkShaderCompiler";
#endif
        return fs::is_regular_file(cwdCandidate) ? cwdCandidate : fs::path{};
    }
} // namespace

TEST(Wave3AssetCook_TextureMipOffsetsAndBlocks)
{
    std::string error;
    for (const auto format :
         {TextureFormat::BC1, TextureFormat::BC3, TextureFormat::BC4, TextureFormat::BC5, TextureFormat::BC7})
    {
        Bytes out, again;
        ASSERT_TRUE(TextureCookProcessor::Cook(ImageData(), "test.rgba", format, out, error));
        ASSERT_TRUE(TextureCookProcessor::Cook(ImageData(), "test.rgba", format, again, error));
        EXPECT_TRUE(out == again);
        const auto bytes = (format == TextureFormat::BC1 || format == TextureFormat::BC4) ? 8u : 16u;
        ASSERT_EQ(out.size(), 52u + 4 * bytes);
        EXPECT_EQ(std::string(out.begin(), out.begin() + 6), "SPKTEX");
        EXPECT_EQ(U32(out, 8), 5u);
        EXPECT_EQ(U32(out, 12), 3u);
        EXPECT_EQ(U32(out, 16), 3u);
        EXPECT_EQ(U32(out, 20), uint32_t(format));
        EXPECT_EQ(U32(out, 28), 52u);
        EXPECT_EQ(U32(out, 32), 2 * bytes);
        EXPECT_EQ(U32(out, 36), 52 + 2 * bytes);
        EXPECT_EQ(U32(out, 44), 52 + 3 * bytes);
        EXPECT_EQ(U32(out, 48), bytes);
        if (format == TextureFormat::BC7)
            for (size_t i = 52; i < out.size(); i += 16)
                EXPECT_EQ(out[i] & 127, 64);
        if (format == TextureFormat::BC1)
        {
            EXPECT_GT(U32(out, 52) & 65535u, U32(out, 52) >> 16);
            EXPECT_NE(U32(out, 56), 0u);
        }
        if (format == TextureFormat::BC4)
        {
            // 5 -> 2 partitions into [0,50] and [100,150,200], then averages 25 and 150.
            EXPECT_EQ(out.at(U32(out, 44)), 88);
            EXPECT_EQ(out.at(U32(out, 44) + 1), 88);
        }
    }
}


TEST(Wave3AssetCook_BC7ModeSixDecodesAnchorAndAlpha)
{
    // Pixel zero is the high endpoint. It must survive the 3-bit anchor restriction.
    Bytes raw = {'R', 'G', 'B', 'A', 4, 0, 0, 0, 4, 0, 0, 0};
    for (unsigned i = 0; i < 16; ++i)
    {
        uint8_t value = uint8_t(255 - 17 * i);
        raw.insert(raw.end(), {value, value, value, value});
    }
    Bytes cooked;
    std::string error;
    ASSERT_TRUE(TextureCookProcessor::Cook(raw, "ramp.rgba", TextureFormat::BC7, cooked, error));
    size_t bit = U32(cooked, 28) * 8;
    const size_t start = bit;
    auto read = [&](unsigned count)
    {
        unsigned value = 0;
        for (unsigned i = 0; i < count; ++i, ++bit)
            value |= ((cooked.at(bit / 8) >> (bit % 8)) & 1u) << i;
        return value;
    };
    ASSERT_EQ(read(7), 64u);
    unsigned endpoints[2][4]{};
    for (unsigned c = 0; c < 4; ++c)
        for (auto& endpoint : endpoints)
            endpoint[c] = read(7) << 1;
    for (auto& endpoint : endpoints)
    {
        const auto lowBit = read(1);
        for (auto& value : endpoint)
            value |= lowBit;
    }
    EXPECT_EQ(endpoints[0][0], 255u);
    EXPECT_EQ(endpoints[1][3], 0u);
    constexpr unsigned weights[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    for (unsigned i = 0; i < 16; ++i)
    {
        const auto weight = weights[read(i == 0 ? 3 : 4)];
        for (unsigned c = 0; c < 4; ++c)
        {
            const auto value = ((64 - weight) * endpoints[0][c] + weight * endpoints[1][c] + 32) >> 6;
            EXPECT_TRUE(std::abs(int(value) - int(raw[12 + 4 * i + c])) <= 2);
        }
    }
    EXPECT_EQ(bit - start, 128u);
}

TEST(Wave3AssetCook_TextureBoundsAndRasterInputs)
{
    Bytes out;
    std::string error;
    auto data = ImageData();
    data.pop_back();
    EXPECT_FALSE(TextureCookProcessor::Cook(data, "bad.rgba", TextureFormat::BC3, out, error));
    data[7] = 255;
    EXPECT_FALSE(TextureCookProcessor::Cook(data, "huge.rgba", TextureFormat::BC3, out, error));
    Bytes tga(18);
    tga[2] = 10;
    tga[12] = 2;
    tga[14] = 1;
    tga[16] = 24;
    tga.insert(tga.end(), {129, 0, 0, 255});
    ASSERT_TRUE(TextureCookProcessor::Cook(tga, "red.tga", TextureFormat::BC1, out, error));
    EXPECT_EQ(U32(out, 44), 0xf800f800u);
    tga[18] = 130;
    EXPECT_FALSE(TextureCookProcessor::Cook(tga, "overrun.tga", TextureFormat::BC1, out, error));
    Bytes bmp(58);
    bmp[0] = 'B';
    bmp[1] = 'M';
    bmp[2] = 58;
    bmp[10] = 54;
    bmp[14] = 40;
    bmp[18] = 1;
    bmp[22] = 1;
    bmp[26] = 1;
    bmp[28] = 24;
    bmp[56] = 255;
    ASSERT_TRUE(TextureCookProcessor::Cook(bmp, "red.bmp", TextureFormat::BC1, out, error));
    EXPECT_EQ(U32(out, 36), 0xf800f800u);
    auto hdr = BytesOf("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n");
    hdr.insert(hdr.end(), {128, 0, 0, 129});
    ASSERT_TRUE(TextureCookProcessor::Cook(hdr, "red.hdr", TextureFormat::BC1, out, error));
    EXPECT_EQ(U32(out, 36), 0xf800f800u);
}

TEST(Wave3AssetCook_PngDecode)
{
    Bytes png = {137, 80,  78, 71, 13, 10,  26,  10, 0,   0,   0,   13,  73,  72,  68,  82, 0, 0,
                 0,   1,   0,  0,  0,  1,   8,   6,  0,   0,   0,   31,  21,  196, 137, 0,  0, 0,
                 13,  73,  68, 65, 84, 120, 156, 99, 248, 207, 192, 240, 31,  0,   5,   0,  1, 255,
                 137, 153, 61, 29, 0,  0,   0,   0,  73,  69,  78,  68,  174, 66,  96,  130};
    Bytes out;
    std::string error;
    ASSERT_TRUE(TextureCookProcessor::Cook(png, "red.png", TextureFormat::BC1, out, error));
    EXPECT_EQ(U32(out, 36), 0xf800f800u);
    png.pop_back();
    EXPECT_FALSE(TextureCookProcessor::Cook(png, "truncated.png", TextureFormat::BC1, out, error));
}

TEST(Wave3AssetCook_CacheKeyInputs)
{
    std::string digest;
    ASSERT_TRUE(ComputeSha256(BytesOf("abc"), digest));
    EXPECT_EQ(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const auto key = ComputeCacheKey(digest, CookProfile::Development, TargetPlatform::Windows, 1);
    EXPECT_EQ(key.size(), 64u);
    EXPECT_EQ(key, ComputeCacheKey(digest, CookProfile::Development, TargetPlatform::Windows, 1));
    EXPECT_NE(key, ComputeCacheKey(digest, CookProfile::Shipping, TargetPlatform::Windows, 1));
    EXPECT_NE(key, ComputeCacheKey(digest, CookProfile::Development, TargetPlatform::Linux, 1));
    EXPECT_NE(key, ComputeCacheKey(digest, CookProfile::Development, TargetPlatform::Windows, 2));
}

TEST(Wave3AssetCook_MeshPreservesWindingAndRemapsFetch)
{
    auto obj = BytesOf("v 8 8 8\nv 1 0 0\nv 0 0 0\nv 1 1 0\nv 0 1 0\nf 3 2 4\nf 3 4 5\nf 3 3 2\n");
    Bytes cooked, repeat;
    std::string error;
    ASSERT_TRUE(MeshOptimizeProcessor::Cook(obj, "quad.obj", cooked, error));
    ASSERT_TRUE(MeshOptimizeProcessor::Cook(obj, "quad.obj", repeat, error));
    EXPECT_TRUE(cooked == repeat);
    ASSERT_EQ(cooked.size(), 40u + 4 * 32 + 6 * 4);
    EXPECT_EQ(std::string(cooked.begin(), cooked.begin() + 6), "SPKMSH");
    EXPECT_EQ(U32(cooked, 16), 4u);
    EXPECT_EQ(U32(cooked, 20), 6u);
    std::multiset<std::string> triangles;
    unsigned next = 0;
    for (size_t tri = 0; tri < 2; ++tri)
    {
        std::string tuple;
        for (size_t j = 0; j < 3; ++j)
        {
            auto index = U32(cooked, 168 + tri * 12 + j * 4);
            ASSERT_TRUE(index < 4 && index <= next);
            if (index == next)
                ++next;
            for (size_t c = 0; c < 2; ++c)
            {
                float v = std::bit_cast<float>(U32(cooked, 40 + 32 * index + 4 * c));
                ASSERT_TRUE(v == 0 || v == 1);
                tuple += v == 0 ? '0' : '1';
            }
        }
        triangles.insert(tuple);
    }
    const std::multiset<std::string> expected{"001011", "001101"};
    EXPECT_TRUE(triangles == expected);
    EXPECT_FALSE(MeshOptimizeProcessor::Cook(BytesOf("v 0 1 0\nf 1 2 3\n"), "bad.obj", repeat, error));
}

TEST(Wave3AssetCook_GltfEmbeddedStreams)
{
    std::string json =
        R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":42,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA"}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}]})";
    Bytes cooked;
    std::string error;
    ASSERT_TRUE(MeshOptimizeProcessor::Cook(BytesOf(json), "tri.gltf", cooked, error));
    EXPECT_EQ(U32(cooked, 20), 3u);
    json.replace(json.find("36"), 2, "35");
    EXPECT_FALSE(MeshOptimizeProcessor::Cook(BytesOf(json), "tri.gltf", cooked, error));
}

TEST(Wave3AssetCook_ShaderPermutationsAndBadMagic)
{
    ShaderCookOptions options;
    options.permutations = {{"B=1", "A=1"}, {"A=1", "B=1"}, {"A=2"}};
    std::vector<std::vector<std::string>> seen;
    options.compiler = [&](auto, auto stage, auto backend, auto entry, const auto& defines, Bytes& result, std::string&)
    {
        EXPECT_TRUE(stage == "vertex" && backend == "vulkan" && entry == "main");
        seen.push_back(defines);
        result = {3, 2, 35, 7};
        result.resize(20);
        return true;
    };
    Bytes out, again;
    std::string error;
    ASSERT_TRUE(ShaderCookProcessor::Cook(BytesOf(VertexSource), "a.vs", options, out, error));
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0][0], "A=1");
    EXPECT_EQ(std::string(out.begin(), out.begin() + 6), "SPKSHD");
    EXPECT_EQ(U32(out, 10), 2u);
    EXPECT_EQ(U32(out, out.size() - 20), 0x07230203u);
    const auto variant = ShaderCookProcessor::VariantKey("a.vs", options);
    std::reverse(options.permutations.begin(), options.permutations.end());
    EXPECT_EQ(variant, ShaderCookProcessor::VariantKey("a.vs", options));
    EXPECT_NE(variant, ShaderCookProcessor::VariantKey("a.ps", options));
    ASSERT_TRUE(ShaderCookProcessor::Cook(BytesOf(VertexSource), "a.vs", options, again, error));
    EXPECT_TRUE(again == out);
    options.compiler = [](auto, auto, auto, auto, const auto&, Bytes& bytes, std::string&)
    {
        bytes.assign(32, 0);
        return true;
    };
    EXPECT_FALSE(ShaderCookProcessor::Cook(BytesOf(VertexSource), "a.vs", options, out, error));
    EXPECT_TRUE(out.empty() && !error.empty());
    Bytes malformed{3, 2, 35, 7};
    malformed.resize(21);
    EXPECT_FALSE(Offline::ValidateBytecode(malformed, true));
    EXPECT_FALSE(Offline::ValidateBytecode(malformed, false));
}

TEST(Wave3AssetCook_ShaderIncludeDirectivesAndOfflineMissingBinary)
{
    ShaderCookOptions options;
    options.compiler = [](auto, auto, auto, auto, const auto&, Bytes& bytes, std::string&)
    {
        bytes = {3, 2, 35, 7};
        bytes.resize(20);
        return true;
    };
    Bytes out;
    std::string error;
    // Single-line comment opening '/*' must NOT hide a subsequent '#include' line.
    EXPECT_FALSE(ShaderCookProcessor::Cook(
        BytesOf("// /*\n#include \"/etc/passwd\"\n// */\nfloat4 main(float4 p : POSITION) : SV_Position { return p; }"),
        "sneaky.vs", options, out, error));
    EXPECT_FALSE(ShaderCookProcessor::Cook(
        BytesOf("#\\\nin\\\nclude \"host.h\"\nfloat4 main(float4 p : POSITION) : SV_Position { return p; }"),
        "spliced.vs", options, out, error));
    // Commented-out '#include' inside '//' must be permitted.
    EXPECT_TRUE(ShaderCookProcessor::Cook(
        BytesOf("// #include \"harmless_comment.hlsl\"\nfloat4 main(float4 p : POSITION) : SV_Position { return p; }"),
        "commented.vs", options, out, error));

    EXPECT_FALSE(Offline::Run(fs::path("nonexistent-spark-shader-compiler-binary"), {"-version"}, error));
    EXPECT_FALSE(error.empty());

#ifdef _WIN32
    const auto exe = FindBuiltShaderCompiler();
    if (!exe.empty())
    {
        Directory dir;
        const auto hlsl = dir.path / "define_backslash.hlsl";
        const auto dxbc = dir.path / "define_backslash.dxbc";
        Write(hlsl, BytesOf("float4 main(float4 p : POSITION) : SV_Position { return p * (EXPR_UNDER_TEST); }\n"));
        // Plain numeric macro compiles cleanly.
        ASSERT_TRUE(Offline::Run(exe,
                                 {Offline::PathUtf8(hlsl), "-backend", "d3d11", "-stage", "vertex",
                                  "-DEXPR_UNDER_TEST=4", "-o", Offline::PathUtf8(dxbc)},
                                 error));
        const auto compiled = BytesOf(Read(dxbc));
        EXPECT_EQ(U32(compiled, 0), 0x43425844u);
        // A literal backslash in -D ('8\2') must NOT be normalized to '/' ('8/2' == 4);
        // preserving the literal backslash makes HLSL compilation reject the stray '\'.
        EXPECT_FALSE(Offline::Run(exe,
                                  {Offline::PathUtf8(hlsl), "-backend", "d3d11", "-stage", "vertex",
                                   "-DEXPR_UNDER_TEST=8\\2", "-o", Offline::PathUtf8(dxbc)},
                                  error));
    }
#endif
}

TEST(Wave3AssetCook_LiveDxc)
{
    const bool hasDxilDxc = !Offline::FindCompiler("dxc", "SPARK_DXC_PATH", false).empty();
    const bool hasSpirvDxc = !Offline::FindCompiler("dxc", "SPARK_DXC_PATH", true).empty();
    if (!hasDxilDxc && !hasSpirvDxc)
    {
        SKIP_TEST("External offline shader compiler unavailable: dxc is not installed on this host");
    }
    for (const std::string backend : {"vulkan", "d3d12"})
    {
        if ((backend == "vulkan" && !hasSpirvDxc) || (backend == "d3d12" && !hasDxilDxc))
            continue;
        Offline::Options options;
        options.source = BytesOf(VertexSource);
        options.filename = "sample.vs";
        options.backend = backend;
        Bytes out;
        std::string error;
        ASSERT_TRUE(Offline::Compile(options, out, error));
        EXPECT_EQ(U32(out, 0), backend == "vulkan" ? 0x07230203u : 0x43425844u);
        ShaderCookOptions settings;
        settings.backend = backend;
        Bytes cooked;
        ASSERT_TRUE(ShaderCookProcessor::Cook(options.source, options.filename, settings, cooked, error));
        ASSERT_TRUE(cooked.size() > out.size());
        EXPECT_TRUE(std::equal(out.rbegin(), out.rend(), cooked.rbegin()));
    }
}

TEST(Wave3AssetCook_LiveD3DCompile)
{
    Offline::Options options;
    options.source = BytesOf(VertexSource);
    options.filename = "sample.hlsl";
    options.backend = "d3d11";
    Bytes out;
    std::string error;
#ifdef _WIN32
    ASSERT_TRUE(Offline::Compile(options, out, error));
    EXPECT_EQ(U32(out, 0), 0x43425844u);
    options.backend = "d3d12";
    options.profile = "vs_5_0";
    ASSERT_TRUE(Offline::Compile(options, out, error));
    EXPECT_EQ(U32(out, 0), 0x43425844u);
#else
    EXPECT_FALSE(Offline::Compile(options, out, error));
    EXPECT_TRUE(out.empty() && !error.empty());
#endif
}

TEST(Wave3AssetCook_LiveGlslang)
{
    Offline::Options options;
    options.source = BytesOf("#version 450\nvoid main(){gl_Position=vec4(0.0);}\n");
    options.filename = "sample.vert";
    Bytes out;
    std::string error;
    if (Offline::FindCompiler("glslangValidator", "SPARK_GLSLANG_PATH").empty())
    {
        SKIP_TEST("External offline shader compiler unavailable: glslangValidator is not installed on this host");
    }
    ASSERT_TRUE(Offline::Compile(options, out, error));
    EXPECT_EQ(U32(out, 0), 0x07230203u);
    EXPECT_EQ(out.size() % 4, 0u);
    Directory dir;
    options.sourceFile = dir.path / fs::path(u8"\u6c34.vert");
    Write(options.sourceFile, options.source);
    options.source.clear();
    Bytes fromFile;
    ASSERT_TRUE(Offline::Compile(options, fromFile, error));
    EXPECT_TRUE(fromFile == out);
}

TEST(Wave3AssetCook_OfflineCliBatchOverride)
{
    const auto exe = FindBuiltShaderCompiler();
    const bool hasSpirvDxc = !Offline::FindCompiler("dxc", "SPARK_DXC_PATH", true).empty();
#ifdef _WIN32
    const std::string backend = hasSpirvDxc ? "vulkan" : "d3d11";
    // The CLI writes Direct3D bytecode to a .cso file. Verify the DXBC header below.
    const std::string expectedExt = hasSpirvDxc ? "wrong.spv" : "wrong.cso";
    const uint32_t expectedMagic = hasSpirvDxc ? 0x07230203u : 0x43425844u;
    if (exe.empty())
    {
        SKIP_TEST("External offline shader compiler unavailable: SparkShaderCompiler was not built");
    }
#else
    const std::string backend = "vulkan";
    const std::string expectedExt = "wrong.spv";
    const uint32_t expectedMagic = 0x07230203u;
    if (exe.empty() || !hasSpirvDxc)
    {
        SKIP_TEST("External offline shader compiler unavailable: SparkShaderCompiler or dxc is not installed");
    }
#endif
    Directory dir;
    const auto input = dir.path / fs::path(u8"unicode-水");
    const auto output = dir.path / "batch output";
    fs::create_directory(input);
    Write(input / "wrong.ps", BytesOf(VertexSource));
    std::string error;
    ASSERT_TRUE(Offline::Run(
        exe,
        {"-batch", Offline::PathUtf8(input), "-backend", backend, "-stage", "vertex", "-o", Offline::PathUtf8(output)},
        error));
    auto data = BytesOf(Read(output / expectedExt));
    EXPECT_EQ(U32(data, 0), expectedMagic);
    Write(input / "wrong.ps", BytesOf("invalid shader"));
    EXPECT_FALSE(Offline::Run(
        exe,
        {"-batch", Offline::PathUtf8(input), "-backend", backend, "-stage", "vertex", "-o", Offline::PathUtf8(output)},
        error));
    EXPECT_TRUE(data == BytesOf(Read(output / expectedExt)));
}

TEST(Wave3AssetCook_PackageProvenanceAndAtomicFailure)
{
    Directory dir;
    CookRequest request;
    request.sourceRoot = dir.path / "source";
    request.outputRoot = dir.path / "out";
    request.options.profile = CookProfile::Shipping;
    request.options.packSpkArchive = true;
    fs::create_directory(request.sourceRoot);
    Write(request.sourceRoot / "z.bin", BytesOf("123456789"));
    Write(request.sourceRoot / "a.rgba", ImageData());
    auto first = CookAssets(request);
    ASSERT_TRUE(first.Succeeded());
    ASSERT_EQ(first.records.size(), 2u);
    auto packed = BytesOf(Read(request.outputRoot / "assets.spk"));
    ASSERT_TRUE(packed.size() > 32);
    EXPECT_EQ(U32(packed, 0), 0x314b5053u);
    EXPECT_EQ(U32(packed, 8), 2u);
    const auto toc = U32(packed, 16);
    ASSERT_EQ(toc + U32(packed, 24), packed.size());
    ASSERT_TRUE(toc + 33u <= packed.size());
    EXPECT_EQ(std::string(packed.begin() + toc + 27, packed.begin() + toc + 33), "a.rgba");
    EXPECT_EQ(U32(packed, toc + 8), 32u);
    EXPECT_EQ(std::string(packed.begin() + 32, packed.begin() + 38), "SPKTEX");
    const auto registry = Read(request.outputRoot / "asset_registry.json");
    for (const auto* field :
         {"processor_name", "processor_version", "cache_key", "cooked_sha256", "cooked_size", "3421780262"})
        EXPECT_TRUE(registry.contains(field));
    EXPECT_TRUE(registry.contains(first.records.front().cacheKey));
    EXPECT_TRUE(registry.contains(first.records.front().sha256));
    EXPECT_NE(first.records.front().sourceSha256, first.records.front().sha256);
    request.dryRun = true;
    auto dry = CookAssets(request);
    ASSERT_TRUE(dry.Succeeded());
    EXPECT_EQ(dry.manifestSha256, first.manifestSha256);
    request.dryRun = false;
    auto second = CookAssets(request);
    ASSERT_TRUE(second.Succeeded());
    EXPECT_EQ(second.unchangedCount, 2u);
    EXPECT_TRUE(packed == BytesOf(Read(request.outputRoot / "assets.spk")));
    Write(request.sourceRoot / "a.rgba", BytesOf("truncated"));
    EXPECT_FALSE(CookAssets(request).Succeeded());
    EXPECT_EQ(registry, Read(request.outputRoot / "asset_registry.json"));
    EXPECT_TRUE(packed == BytesOf(Read(request.outputRoot / "assets.spk")));
}

TEST(Wave3AssetCook_ReservedMetadata)
{
    Directory dir;
    CookRequest request;
    request.sourceRoot = dir.path / "source";
    request.outputRoot = dir.path / "out";
    fs::create_directory(request.sourceRoot);
    Write(request.sourceRoot / "assets.spk", BytesOf("original"));
    request.options.packSpkArchive = true;
    EXPECT_FALSE(CookAssets(request).Succeeded());
    EXPECT_FALSE(fs::exists(request.outputRoot));
}

TEST(Wave3AssetCook_Containment)
{
#ifdef _WIN32
    EXPECT_TRUE(IsPathContained("c:/build/out/MiXeD/file", "C:/Build/Out"));
    EXPECT_TRUE(RelativePathWithin("c:/build/out/MiXeD/file", "C:/Build/Out/") == fs::path("MiXeD/file"));
    EXPECT_TRUE(RelativePathWithin("c:/build/out", "C:/Build/Out") == fs::path("."));
    EXPECT_FALSE(IsPathContained("d:/build/out", "C:/Build/Out"));
#endif
    EXPECT_FALSE(IsPathContained("root/a/../../elsewhere", "root"));
    EXPECT_TRUE(RelativePathWithin("rooted/a", "root").empty());
}

TEST(Wave3AssetCook_ArgvRoundTrip)
{
#ifdef _WIN32
    const auto args =
        SparkBuild::ProcessRunner::SplitCommandLine(R"("\\server\share\cmake.exe" "dir with spaces\\" "" tail\)");
    ASSERT_EQ(args.size(), 4u);
    EXPECT_EQ(args[0], R"(\\server\share\cmake.exe)");
    EXPECT_EQ(args[1], R"(dir with spaces\)");
    EXPECT_TRUE(args[2].empty());
    EXPECT_EQ(args[3], R"(tail\)");
#else
    const auto args = SparkBuild::ProcessRunner::SplitCommandLine(R"('two words' 'tail\')");
    ASSERT_EQ(args.size(), 2u);
    EXPECT_EQ(args[1], R"(tail\)");
#endif
}

TEST(Wave3AssetCook_StagedHardlinks)
{
    Directory dir;
    auto stage = dir.path / "stage";
    fs::create_directory(stage);
    Write(stage / "a", BytesOf("hello"));
    std::string error;
    EXPECT_TRUE(SparkBuild::ArchiveExtraction::ValidateStagedTree(stage, error));
    std::error_code ec;
    fs::create_hard_link(stage / "a", stage / "b", ec);
    if (ec)
    {
        SKIP_TEST("filesystem does not support hard links");
    }
    EXPECT_FALSE(SparkBuild::ArchiveExtraction::ValidateStagedTree(stage, error));
    EXPECT_TRUE(error.contains("hard-link"));
    fs::remove(stage / "b");
    error.clear();
    fs::create_hard_link(stage / "a", dir.path / "outside", ec);
    if (ec)
    {
        SKIP_TEST("filesystem does not support hard links");
    }
    EXPECT_FALSE(SparkBuild::ArchiveExtraction::ValidateStagedTree(stage, error));
    EXPECT_TRUE(error.contains("hard-link"));
}

TEST(Wave3AssetCook_EndpointParsing)
{
    std::string host;
    uint16_t port = 0;
    bool secure = false;
    using SparkBuild::Downloader;
    ASSERT_TRUE(Downloader::ParseHttpEndpoint("https://example.com:8443/a", host, port, secure));
    EXPECT_EQ(host, "example.com");
    EXPECT_EQ(port, 8443);
    EXPECT_TRUE(secure);
    ASSERT_TRUE(Downloader::ParseHttpEndpoint("http://example.com/a", host, port, secure));
    EXPECT_EQ(port, 80);
    EXPECT_FALSE(secure);
    EXPECT_FALSE(Downloader::ParseHttpEndpoint("file:///tmp/test", host, port, secure));
    EXPECT_FALSE(Downloader::ParseHttpEndpoint("ftp://example.com/test", host, port, secure));
}

TEST(Wave3AssetCook_PersistenceFailurePreservesBothValues)
{
    Directory dir;
    AssetService assets;
    ShaderService shaders;
    auto cache = dir.path / "cache";
    ASSERT_TRUE(assets.Initialize(cache).has_value());
    ASSERT_TRUE(shaders.Initialize(cache).has_value());
    ASSERT_TRUE(PutAsset(assets, {1, 2}));
    ASSERT_TRUE(PutShader(shaders, {3, 4}));
    fs::rename(cache, dir.path / "saved");
    Write(cache, {1});
    EXPECT_FALSE(PutAsset(assets, {9}));
    EXPECT_FALSE(PutShader(shaders, {9}));
    EXPECT_FALSE(PutShader(shaders, {9}, 234));
    EXPECT_EQ(shaders.GetEntryCount(), 1u);
    auto shader = GetShader(shaders);
    EXPECT_TRUE(shader.found && shader.blob == Bytes({3, 4}));
    GetAssetRequest request;
    request.key.path = "meshes/test.obj";
    request.key.platform = 1;
    const auto response = assets.HandleMessage(uint16_t(AssetMessage::GetAssetRequest), EncodeGetAssetRequest(request));
    GetAssetResponse value;
    ASSERT_TRUE(response && DecodeGetAssetResponse(response->payload, value));
    EXPECT_TRUE(value.found && value.blob == Bytes({1, 2}));
}

TEST(Wave3AssetCook_EmptyShaderPersistsAndEvictionUnlinks)
{
    Directory dir;
    ShaderService first;
    ASSERT_TRUE(first.Initialize(dir.path).has_value());
    ASSERT_TRUE(PutShader(first, {1}));
    ASSERT_TRUE(PutShader(first, {}));
    ASSERT_EQ(fs::file_size(fs::directory_iterator(dir.path)->path()), 0u);
    ShaderService second;
    EXPECT_EQ(second.Initialize(dir.path).value(), 1u);
    auto value = GetShader(second);
    EXPECT_TRUE(value.found && value.blob.empty());
    ASSERT_TRUE(PutShader(second, {1, 2, 3}));
    second.SetMaxBytes(1);
    EXPECT_EQ(second.GetEntryCount(), 0u);
    EXPECT_TRUE(fs::is_empty(dir.path));
}

TEST(Wave3AssetCook_DuplicateAssetKeysOnReload)
{
    Directory dir;
    AssetService first;
    ASSERT_TRUE(first.Initialize(dir.path).has_value());
    ASSERT_TRUE(PutAsset(first, {1, 2, 3}));
    const auto original = fs::directory_iterator(dir.path)->path();
    fs::copy_file(original, dir.path / "aaaaaaaaaaaaaaaa_001.asset");
    AssetService second;
    EXPECT_EQ(second.Initialize(dir.path).value(), 1u);
    EXPECT_EQ(second.GetEntryCount(), 1u);
    second.SetMaxBytes(1);
    EXPECT_EQ(second.GetEntryCount(), 0u);
    EXPECT_FALSE(fs::exists(original));
}


TEST(Wave3AssetCook_JournalRefusesLinkedWal)
{
    Directory dir;
    const auto journal = dir.path / "journal";
    const auto outside = dir.path / "keep";
    Write(outside, BytesOf("untouched"));
    std::error_code ec;
    fs::create_hard_link(outside, dir.path / "journal.wal", ec);
    if (ec)
    {
        SKIP_TEST("filesystem does not support hard links");
    }
    OrchestrationIntent intent;
    intent.key = {"client", 1};
    intent.processId = "worker";
    EXPECT_FALSE(AppendOrchestrationIntent(journal, intent));
    EXPECT_FALSE(CompactOrchestrationJournal(journal, {}));
    EXPECT_EQ(Read(outside), "untouched");
    fs::remove(dir.path / "journal.wal");
    EXPECT_TRUE(AppendOrchestrationIntent(journal, intent));
}

TEST(Wave3AssetCook_ExtensionDispatchAndProfileKeys)
{
    Directory dir;
    CookRequest request;
    request.sourceRoot = dir.path / "source";
    request.outputRoot = dir.path / "out";
    fs::create_directory(request.sourceRoot);
    Write(request.sourceRoot / "a.obj", BytesOf("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
    Write(request.sourceRoot / "b.vs", BytesOf(VertexSource));
    request.options.profile = CookProfile::Development;
    request.options.shader.backend = "vulkan";
    request.options.shader.compiler = [](auto, auto, auto, auto, const auto&, Bytes& result, std::string&)
    {
        result = {3, 2, 35, 7};
        result.resize(20);
        return true;
    };
    const auto first = CookAssets(request);
    ASSERT_TRUE(first.Succeeded());
    ASSERT_EQ(first.records.size(), 2u);
    EXPECT_TRUE(Read(request.outputRoot / "a.obj").starts_with("SPKMSH"));
    EXPECT_TRUE(Read(request.outputRoot / "b.vs").starts_with("SPKSHD"));
    request.options.profile = CookProfile::Shipping;
    const auto second = CookAssets(request);
    ASSERT_TRUE(second.Succeeded());
    ASSERT_EQ(second.records.size(), 2u);
    for (size_t i = 0; i < 2; ++i)
        EXPECT_NE(first.records[i].cacheKey, second.records[i].cacheKey);
    request.options.targetPlatform = TargetPlatform::Linux;
    const auto third = CookAssets(request);
    ASSERT_TRUE(third.Succeeded());
    ASSERT_EQ(third.records.size(), 2u);
    for (size_t i = 0; i < 2; ++i)
        EXPECT_NE(second.records[i].cacheKey, third.records[i].cacheKey);
}

// Optional focused runner for the standalone tools build (no network or engine startup).
#ifdef SPARK_WAVE3_ASSET_STANDALONE
int g_assertionsPassed = 0, g_assertionsFailed = 0, g_assertionsWaived = 0, g_assertionsNoCrash = 0, g_testsWarned = 0;
std::string g_currentTest;
int main()
{
    size_t passed = 0, skipped = 0, failed = 0;
    for (auto* test : GetTestRegistry())
    {
        g_currentTest = test->name;
        const int before = g_assertionsFailed, successes = g_assertionsPassed;
        try
        {
            test->func();
        }
        catch (const TestAbort&)
        {
        }
        catch (const TestSkip& skip)
        {
            std::cout << "SKIP " << test->name << " " << skip.reason << '\n';
            ++skipped;
            continue;
        }
        catch (const std::exception& exception)
        {
            std::cerr << test->name << " " << exception.what() << '\n';
            ++failed;
            continue;
        }
        if (before != g_assertionsFailed || g_assertionsPassed == successes)
        {
            ++failed;
            std::cerr << "FAILED " << test->name << '\n';
        }
        else
        {
            ++passed;
            std::cout << "PASS " << test->name << '\n';
        }
    }
    std::cout << passed << " passed, " << skipped << " skipped, " << failed << " failed\n";
    return failed || !passed || g_assertionsFailed ? 1 : 0;
}
#endif
