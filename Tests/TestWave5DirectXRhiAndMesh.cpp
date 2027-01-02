// The integration owner registers this source in SparkTests.
#include "TestFramework.h"
#include "Graphics/RHI/RHIFormatUtils.h"

#ifdef _WIN32
#include "Graphics/RHI/D3D11/D3D11Device.h"
#include "Graphics/Mesh.h"
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef SPARK_NO_D3D12
#include "Graphics/RHI/D3D12/D3D12Device.h"

namespace Spark::RHI::D3D12
{
    extern DXGI_FORMAT ResolveD3D12SwapChainBufferFormat(PixelFormat format);
    extern DXGI_FORMAT ResolveD3D12SwapChainRtvFormat(PixelFormat format);
    extern DXGI_FORMAT BuildD3D12ResourceFormat(const RHITextureDesc& desc);
    extern D3D12_SHADER_RESOURCE_VIEW_DESC BuildD3D12SrvDesc(const RHITextureDesc& desc);
    extern D3D12_RENDER_TARGET_VIEW_DESC BuildD3D12RtvDesc(const RHITextureDesc& desc);
    extern D3D12_DEPTH_STENCIL_VIEW_DESC BuildD3D12DsvDesc(const RHITextureDesc& desc);
    extern D3D12_UNORDERED_ACCESS_VIEW_DESC BuildD3D12UavDesc(const RHITextureDesc& desc);
} // namespace Spark::RHI::D3D12
#endif
#endif

namespace
{
    using namespace Spark::RHI;

    TEST(Wave5DirectX_SrgbViewsKeepLinearUploadLayout)
    {
        RHITextureDesc desc;
        desc.width = 17;
        for (auto format : {PixelFormat::R8G8B8A8_UNORM_SRGB, PixelFormat::B8G8R8A8_UNORM_SRGB})
        {
            desc.format = format;
            EXPECT_TRUE(IsSRGBFormat(format));
            EXPECT_EQ(GetTextureUploadLayout(desc, 0).rowBytes, 68u);
        }
        EXPECT_FALSE(IsSRGBFormat(PixelFormat::R8G8B8A8_UNORM));
        EXPECT_FALSE(IsSRGBFormat(PixelFormat::B8G8R8A8_UNORM));
    }

#ifdef _WIN32
    // Both backends read this Win32 override. Never initialize on a failed override,
    // and restore the process environment even when initialization throws.
    void InitializeWarp(IRHIDevice& device, const RHIDeviceDesc& settings = {})
    {
        constexpr auto driver = L"SPARK_D3D11_DRIVER";
        std::vector<wchar_t> previous(32768);
        SetLastError(ERROR_SUCCESS);
        const DWORD length = GetEnvironmentVariableW(driver, previous.data(), static_cast<DWORD>(previous.size()));
        const DWORD error = GetLastError();
        ASSERT_TRUE(length < previous.size());
        ASSERT_TRUE(length != 0 || error == ERROR_SUCCESS || error == ERROR_ENVVAR_NOT_FOUND);
        struct RestoreDriver
        {
            const wchar_t* value;
            ~RestoreDriver() { SetEnvironmentVariableW(L"SPARK_D3D11_DRIVER", value); }
        };
        ASSERT_TRUE(SetEnvironmentVariableW(driver, L"warp"));
        RestoreDriver restore{length == 0 && error == ERROR_ENVVAR_NOT_FOUND ? nullptr : previous.data()};
        ASSERT_TRUE(device.Initialize(settings));
    }

    TEST(Wave5DirectX_MapAndUnmapWithoutContext)
    {
        D3D11::D3D11Device device;
        EXPECT_TRUE(device.MapBuffer(nullptr) == nullptr);
        device.UnmapBuffer(nullptr);
        RHIBufferDesc desc;
        desc.access = RHIBufferAccess::Dynamic;
        D3D11::D3D11Buffer buffer(desc, nullptr);
        EXPECT_TRUE(device.MapBuffer(&buffer) == nullptr);
        device.UnmapBuffer(&buffer);
    }

    TEST(Wave5DirectX_MapAndUnmapNullBuffersWithContext)
    {
        D3D11::D3D11Device device;
        InitializeWarp(device);
        ASSERT_TRUE(device.IsSoftwareDevice());
        EXPECT_TRUE(device.MapBuffer(nullptr) == nullptr);
        device.UnmapBuffer(nullptr);
        RHIBufferDesc desc;
        desc.access = RHIBufferAccess::Dynamic;
        D3D11::D3D11Buffer buffer(desc, nullptr);
        EXPECT_TRUE(device.MapBuffer(&buffer) == nullptr);
        device.UnmapBuffer(&buffer);
    }

    TEST(Wave5DirectX_EmptyMeshInputsReturnInvalidArgument)
    {
        Mesh mesh;
        EXPECT_EQ(mesh.CreateFromVertices({}, {0, 1, 2}), E_INVALIDARG);
        EXPECT_EQ(mesh.CreateFromVertices(std::vector<Vertex>(3), {}), E_INVALIDARG);
        EXPECT_EQ(mesh.GetVertexCount(), 0u);
        EXPECT_EQ(mesh.GetIndexCount(), 0u);
    }

    TEST(Wave5DirectX_ObjConfinesDiffuseTexturesAndKeepsGeometry)
    {
        namespace fs = std::filesystem;
        const auto dir = fs::temp_directory_path() / ("SparkWave5Obj-" + std::to_string(GetCurrentProcessId()) + "-" +
                                                      std::to_string(GetTickCount64()));
        ASSERT_TRUE(fs::create_directory(dir));
        struct Cleanup
        {
            fs::path directory;
            ~Cleanup()
            {
                std::error_code ec;
                fs::remove_all(directory, ec);
            }
        } cleanup{dir};

        const auto assets = dir / "assets";
        ASSERT_TRUE(fs::create_directory(assets));
        const auto obj = assets / "triangle.obj";
        const auto outside = dir / "outside.png";
        ASSERT_TRUE(std::ofstream(outside).good());
        ASSERT_TRUE(std::ofstream(assets / "inside.png").good());
        // Windows may require developer mode or elevated rights to create a symlink.
        std::error_code linkError;
        fs::create_symlink(outside, assets / "link.png", linkError);
        {
            std::ofstream materials(assets / "triangle.mtl");
            materials << "newmtl remote\nmap_Kd " << R"(\\127.0.0.1\share\evil.png)" << "\n"
                      << "newmtl parent\nmap_Kd ../outside.png\n"
                      << "newmtl local\nmap_Kd inside.png\n"
                      << "newmtl absolute\nmap_Kd " << outside.generic_string() << "\n";
            std::ofstream geometry(obj);
            geometry << "mtllib triangle.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\n"
                     << "usemtl remote\nf 1 2 3\nusemtl parent\nf 1 2 3\nusemtl local\nf 1 2 3\n"
                     << "usemtl absolute\nf 1 2 3\n";
            if (!linkError)
            {
                materials << "newmtl linked\nmap_Kd link.png\n";
                geometry << "usemtl linked\nf 1 2 3\n";
            }
            ASSERT_TRUE(materials.good() && geometry.good());
        }

        D3D11::D3D11Device device;
        InitializeWarp(device);
        ASSERT_TRUE(device.IsSoftwareDevice());
        Mesh mesh;
        ASSERT_TRUE(SUCCEEDED(mesh.Initialize(device.GetD3D11Device(), device.GetD3D11Context())));
        ASSERT_TRUE(mesh.LoadFromFile(obj.wstring()));
        EXPECT_EQ(mesh.GetIndexCount(), linkError ? 12u : 15u);
        const auto& parts = mesh.GetSubmeshes();
        ASSERT_EQ(parts.size(), linkError ? 4u : 5u);
        EXPECT_TRUE(parts[0].diffuseTexture.empty());
        EXPECT_TRUE(parts[1].diffuseTexture.empty());
        EXPECT_EQ(parts[2].diffuseTexture, fs::canonical(assets / "inside.png").generic_string());
        EXPECT_TRUE(parts[3].diffuseTexture.empty());
        if (!linkError)
        {
            EXPECT_TRUE(parts[4].diffuseTexture.empty());
        }
    }

#ifndef SPARK_NO_D3D12
    using namespace Spark::RHI::D3D12;

    TEST(Wave5DirectX_SwapChainRgba8)
    {
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::R8G8B8A8_UNORM), DXGI_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::R8G8B8A8_UNORM), DXGI_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::R8G8B8A8_UNORM_SRGB), DXGI_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::R8G8B8A8_UNORM_SRGB), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    }

    TEST(Wave5DirectX_SwapChainBgra8)
    {
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::B8G8R8A8_UNORM), DXGI_FORMAT_B8G8R8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::B8G8R8A8_UNORM), DXGI_FORMAT_B8G8R8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::B8G8R8A8_UNORM_SRGB), DXGI_FORMAT_B8G8R8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::B8G8R8A8_UNORM_SRGB), DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
    }

    TEST(Wave5DirectX_SwapChainHighPrecisionAndFallback)
    {
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::R16G16B16A16_FLOAT), DXGI_FORMAT_R16G16B16A16_FLOAT);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::R16G16B16A16_FLOAT), DXGI_FORMAT_R16G16B16A16_FLOAT);
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::R10G10B10A2_UNORM), DXGI_FORMAT_R10G10B10A2_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::R10G10B10A2_UNORM), DXGI_FORMAT_R10G10B10A2_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainBufferFormat(PixelFormat::BC7_UNORM_SRGB), DXGI_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(ResolveD3D12SwapChainRtvFormat(PixelFormat::BC7_UNORM_SRGB), DXGI_FORMAT_R8G8B8A8_UNORM);
    }

    void CheckArrayViews(RHITextureDesc desc, UINT slices)
    {
        const auto rtv = BuildD3D12RtvDesc(desc);
        const auto uav = BuildD3D12UavDesc(desc);
        desc.format = PixelFormat::D32_FLOAT;
        desc.usage = RHITextureUsage::DepthStencil;
        const auto dsv = BuildD3D12DsvDesc(desc);
        ASSERT_EQ(rtv.ViewDimension, D3D12_RTV_DIMENSION_TEXTURE2DARRAY);
        ASSERT_EQ(dsv.ViewDimension, D3D12_DSV_DIMENSION_TEXTURE2DARRAY);
        ASSERT_EQ(uav.ViewDimension, D3D12_UAV_DIMENSION_TEXTURE2DARRAY);
        EXPECT_EQ(rtv.Texture2DArray.ArraySize, slices);
        EXPECT_EQ(dsv.Texture2DArray.ArraySize, slices);
        EXPECT_EQ(uav.Texture2DArray.ArraySize, slices);
    }

    TEST(Wave5DirectX_CubeUsesSixFaces)
    {
        RHITextureDesc desc;
        desc.type = RHITextureType::TextureCube;
        desc.mipLevels = 3;
        const auto srv = BuildD3D12SrvDesc(desc);
        ASSERT_EQ(srv.ViewDimension, D3D12_SRV_DIMENSION_TEXTURECUBE);
        EXPECT_EQ(srv.TextureCube.MipLevels, 3u);
        CheckArrayViews(desc, 6);
    }

    TEST(Wave5DirectX_CubeArrayCountsCubesAndFaces)
    {
        RHITextureDesc desc;
        desc.type = RHITextureType::TextureCubeArray;
        desc.arraySize = 12;
        desc.mipLevels = 4;
        const auto srv = BuildD3D12SrvDesc(desc);
        ASSERT_EQ(srv.ViewDimension, D3D12_SRV_DIMENSION_TEXTURECUBEARRAY);
        EXPECT_EQ(srv.TextureCubeArray.NumCubes, 2u);
        EXPECT_EQ(srv.TextureCubeArray.MipLevels, 4u);
        CheckArrayViews(desc, 12);
    }

    TEST(Wave5DirectX_ExplicitAndImplicitArrays)
    {
        RHITextureDesc desc;
        for (auto type : {RHITextureType::Texture2DArray, RHITextureType::Texture2D})
        {
            desc.type = type;
            desc.arraySize = type == RHITextureType::Texture2DArray ? 1 : 5;
            const auto srv = BuildD3D12SrvDesc(desc);
            ASSERT_EQ(srv.ViewDimension, D3D12_SRV_DIMENSION_TEXTURE2DARRAY);
            EXPECT_EQ(srv.Texture2DArray.ArraySize, desc.arraySize);
            CheckArrayViews(desc, desc.arraySize);
        }
    }

    TEST(Wave5DirectX_VolumeViewsSpanDepth)
    {
        RHITextureDesc desc;
        desc.type = RHITextureType::Texture3D;
        desc.depth = 9;
        desc.mipLevels = 2;
        const auto srv = BuildD3D12SrvDesc(desc);
        const auto rtv = BuildD3D12RtvDesc(desc);
        const auto uav = BuildD3D12UavDesc(desc);
        ASSERT_EQ(srv.ViewDimension, D3D12_SRV_DIMENSION_TEXTURE3D);
        ASSERT_EQ(rtv.ViewDimension, D3D12_RTV_DIMENSION_TEXTURE3D);
        ASSERT_EQ(uav.ViewDimension, D3D12_UAV_DIMENSION_TEXTURE3D);
        EXPECT_EQ(srv.Texture3D.MipLevels, 2u);
        EXPECT_EQ(rtv.Texture3D.WSize, 9u);
        EXPECT_EQ(uav.Texture3D.WSize, 9u);
    }

    TEST(Wave5DirectX_MultisampleViewsExcludeUavs)
    {
        RHITextureDesc desc;
        desc.sampleCount = 4;
        EXPECT_EQ(BuildD3D12SrvDesc(desc).ViewDimension, D3D12_SRV_DIMENSION_TEXTURE2DMS);
        EXPECT_EQ(BuildD3D12RtvDesc(desc).ViewDimension, D3D12_RTV_DIMENSION_TEXTURE2DMS);
        EXPECT_EQ(BuildD3D12DsvDesc(desc).ViewDimension, D3D12_DSV_DIMENSION_TEXTURE2DMS);
        EXPECT_EQ(BuildD3D12UavDesc(desc).ViewDimension, D3D12_UAV_DIMENSION_UNKNOWN);
        desc.arraySize = 3;
        const auto srv = BuildD3D12SrvDesc(desc);
        const auto rtv = BuildD3D12RtvDesc(desc);
        const auto dsv = BuildD3D12DsvDesc(desc);
        ASSERT_EQ(srv.ViewDimension, D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY);
        ASSERT_EQ(rtv.ViewDimension, D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY);
        ASSERT_EQ(dsv.ViewDimension, D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY);
        EXPECT_EQ(srv.Texture2DMSArray.ArraySize, 3u);
        EXPECT_EQ(rtv.Texture2DMSArray.ArraySize, 3u);
        EXPECT_EQ(dsv.Texture2DMSArray.ArraySize, 3u);
        EXPECT_EQ(BuildD3D12UavDesc(desc).ViewDimension, D3D12_UAV_DIMENSION_UNKNOWN);
    }

    void CheckDepthFormats(PixelFormat format, DXGI_FORMAT resource, DXGI_FORMAT depth, DXGI_FORMAT readable)
    {
        RHITextureDesc desc;
        desc.format = format;
        desc.usage = RHITextureUsage::DepthStencil;
        EXPECT_EQ(BuildD3D12ResourceFormat(desc), depth);
        desc.usage = desc.usage | RHITextureUsage::ShaderResource;
        EXPECT_EQ(BuildD3D12ResourceFormat(desc), resource);
        EXPECT_EQ(BuildD3D12DsvDesc(desc).Format, depth);
        EXPECT_EQ(BuildD3D12SrvDesc(desc).Format, readable);
    }

    TEST(Wave5DirectX_SampledD32)
    {
        CheckDepthFormats(PixelFormat::D32_FLOAT, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT,
                          DXGI_FORMAT_R32_FLOAT);
    }

    TEST(Wave5DirectX_SampledD24Stencil)
    {
        CheckDepthFormats(PixelFormat::D24_UNORM_S8_UINT, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT,
                          DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
    }

    TEST(Wave5DirectX_SampledD16)
    {
        CheckDepthFormats(PixelFormat::D16_UNORM, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM,
                          DXGI_FORMAT_R16_UNORM);
    }

    void CheckWarpTexture(D3D12Device& device, const RHITextureDesc& desc, UINT slices, DXGI_FORMAT format)
    {
        auto texture = device.CreateTexture(desc);
        ASSERT_TRUE(texture && texture->IsValid());
        const auto native = static_cast<ID3D12Resource*>(texture->GetNativeHandle())->GetDesc();
        EXPECT_EQ(native.Format, format);
        EXPECT_EQ(native.DepthOrArraySize, slices);
        EXPECT_EQ(native.SampleDesc.Count, desc.sampleCount);
        const bool hasUav = desc.sampleCount == 1 && (desc.usage & RHITextureUsage::UnorderedAccess);
        EXPECT_EQ((native.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0, hasUav);

        auto wrapped = device.WrapNativeTexture(texture->GetNativeHandle(), desc);
        ASSERT_TRUE(wrapped && wrapped->IsValid());

        RHITextureDesc wrongWidth = desc;
        wrongWidth.width = desc.width + 8;
        EXPECT_TRUE(device.WrapNativeTexture(texture->GetNativeHandle(), wrongWidth) == nullptr);

        RHITextureDesc wrongHeight = desc;
        wrongHeight.height = desc.height + 8;
        EXPECT_TRUE(device.WrapNativeTexture(texture->GetNativeHandle(), wrongHeight) == nullptr);

        RHITextureDesc wrongFormat = desc;
        wrongFormat.format = (desc.format == PixelFormat::R16G16B16A16_FLOAT) ? PixelFormat::R8G8B8A8_UNORM
                                                                              : PixelFormat::R16G16B16A16_FLOAT;
        EXPECT_TRUE(device.WrapNativeTexture(texture->GetNativeHandle(), wrongFormat) == nullptr);

        for (auto* view : {texture.get(), wrapped.get()})
        {
            EXPECT_EQ(view->GetDesc().arraySize, slices);
            EXPECT_TRUE(view->GetShaderResourceView() != nullptr);
            EXPECT_EQ(view->GetRenderTargetView() != nullptr, desc.usage & RHITextureUsage::RenderTarget);
            EXPECT_EQ(view->GetDepthStencilView() != nullptr, desc.usage & RHITextureUsage::DepthStencil);
            EXPECT_EQ(static_cast<D3D12Texture*>(view)->GetUAVDescriptor().IsValid(), hasUav);
        }
    }

    TEST(Wave5DirectX_WarpCreatesAndWrapsTextureViews)
    {
        // View creation has no HRESULT. Check the debug queue when Graphics Tools is installed.
        ComPtr<ID3D12Debug> debug;
        RHIDeviceDesc settings;
        settings.enableDebugLayer = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        D3D12Device device;
        InitializeWarp(device, settings);
        ASSERT_TRUE(device.IsSoftwareDevice());

        RHITextureDesc desc;
        desc.width = desc.height = 32;
        desc.usage = RHITextureUsage::ShaderResource | RHITextureUsage::RenderTarget | RHITextureUsage::UnorderedAccess;
        desc.type = RHITextureType::TextureCube;
        CheckWarpTexture(device, desc, 6, DXGI_FORMAT_R8G8B8A8_UNORM);
        desc.type = RHITextureType::Texture2DArray;
        desc.arraySize = 3;
        CheckWarpTexture(device, desc, 3, DXGI_FORMAT_R8G8B8A8_UNORM);
        desc.type = RHITextureType::Texture2D;
        desc.arraySize = 1;
        desc.sampleCount = 4;
        CheckWarpTexture(device, desc, 1, DXGI_FORMAT_R8G8B8A8_UNORM);

        desc.sampleCount = 1;
        desc.usage = RHITextureUsage::DepthStencil | RHITextureUsage::ShaderResource;
        desc.format = PixelFormat::D32_FLOAT;
        CheckWarpTexture(device, desc, 1, DXGI_FORMAT_R32_TYPELESS);
        desc.format = PixelFormat::D24_UNORM_S8_UINT;
        CheckWarpTexture(device, desc, 1, DXGI_FORMAT_R24G8_TYPELESS);
        desc.format = PixelFormat::D16_UNORM;
        CheckWarpTexture(device, desc, 1, DXGI_FORMAT_R16_TYPELESS);

        if (settings.enableDebugLayer)
        {
            const auto counts = device.GetValidationCounts();
            ASSERT_TRUE(counts.active);
            EXPECT_EQ(counts.corruption, 0u);
            EXPECT_EQ(counts.errors, 0u);
            EXPECT_EQ(counts.discarded, 0u);
        }
    }
#endif // SPARK_NO_D3D12
#endif // _WIN32
} // namespace
