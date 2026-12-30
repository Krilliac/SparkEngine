/**
 * @file TestWave15SceneShading.cpp
 * @brief Compare the real editor mesh pass with RenderWorldBasic on the same WARP device.
 */
#include "TestFramework.h"
#include "Engine/ECS/Components.h"
#include "Panels/SceneMeshPass.h"

#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    namespace ScenePaint = SparkEditor::SceneShading;

    struct SceneFiles
    {
        std::filesystem::path root;
        std::string project;

        SceneFiles()
        {
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            root = std::filesystem::temp_directory_path() / ("spark-shading-" + std::to_string(tick));
            ASSERT_TRUE(std::filesystem::create_directory(root));
            const auto utf8 = root.generic_u8string();
            project.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        }

        void Write() const
        {
            const auto dir = root / "Assets";
            ASSERT_TRUE(std::filesystem::create_directory(dir));
            std::ofstream(dir / "Pair.mtl") << "newmtl Red\nKd 0.72 0.06 0.12\nnewmtl Green\nKd 0.04 0.66 0.20\n";
            // Clockwise when viewed from -Z. Each half has its own material range.
            std::ofstream(dir / "Pair.obj") << "mtllib Pair.mtl\n"
                                               "v -1 1 0\nv 0 1 0\nv 1 1 0\nv -1 -1 0\nv 0 -1 0\nv 1 -1 0\n"
                                               "vt 0 1\nvt 0.5 1\nvt 1 1\nvt 0 0\nvt 0.5 0\nvt 1 0\nvn 0 0 -1\n"
                                               "usemtl Red\nf 1/1/1 2/2/1 5/5/1\nf 1/1/1 5/5/1 4/4/1\n"
                                               "usemtl Green\nf 2/2/1 3/3/1 6/6/1\nf 2/2/1 6/6/1 5/5/1\n";
            const auto writeBmp = [&](const char* name, uint8_t r, uint8_t g, uint8_t b)
            {
                std::array<uint8_t, 58> bmp{};
                bmp[0] = 'B';
                bmp[1] = 'M';
                bmp[2] = 58;
                bmp[10] = 54;
                bmp[14] = 40;
                bmp[18] = bmp[22] = bmp[26] = 1;
                bmp[28] = 32;
                bmp[34] = 4;
                bmp[54] = b;
                bmp[55] = g;
                bmp[56] = r;
                bmp[57] = 255;
                std::ofstream out(dir / name, std::ios::binary);
                out.write(reinterpret_cast<const char*>(bmp.data()), static_cast<std::streamsize>(bmp.size()));
                ASSERT_TRUE(out.good());
            };
            writeBmp("Blue.bmp", 28, 48, 210);
            writeBmp("Normal.bmp", 164, 125, 240);
            std::ofstream(dir / "Blue.json")
                << R"({"albedo":"Blue.bmp","normal":"Normal.bmp","roughness":0.24,"tiling":[2,3]})";
        }

        ~SceneFiles()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    };

    ComPtr<ID3DBlob> CompileStudio(const std::string& source, const char* entry, const char* target)
    {
        ComPtr<ID3DBlob> code, errors;
        const HRESULT hr =
            D3DCompile(source.data(), source.size(), "StudioViewport.hlsl", nullptr, nullptr, entry, target,
                       D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(hr) && errors)
        {
            std::cerr << static_cast<const char*>(errors->GetBufferPointer()) << '\n';
        }
        ASSERT_TRUE(SUCCEEDED(hr));
        return code;
    }

    using Pixel = std::array<uint8_t, 4>;
    using Samples = std::array<Pixel, 2>;

    struct ShadingDevice
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        GraphicsEngine graphics;
        Spark::WorldMeshCache cache;
        ComPtr<ID3D11Texture2D> target, staging;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11DepthStencilView> dsv;
        ComPtr<ID3D11RasterizerState> raster;
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11SamplerState> sampler;
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11ShaderResourceView> white;
        ComPtr<ID3D11Buffer> studioFrame, studioObject, sceneFrame, sceneObject;
        ScenePaint::StudioBindings studio{};
        const XMFLOAT3 camera{0, 0, -3};
        const XMMATRIX view = XMMatrixTranslation(0, 0, 3);
        const XMMATRIX projection = XMMatrixOrthographicLH(2, 2, 0.1f, 10);

        ComPtr<ID3D11Buffer> Constants(UINT size) const
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = size;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            ComPtr<ID3D11Buffer> result;
            ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &result)));
            return result;
        }

        ShadingDevice()
        {
            ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                                    D3D11_SDK_VERSION, &device, nullptr, &context)));
            ASSERT_TRUE(SUCCEEDED(graphics.InitializeFromDevice(device.Get(), context.Get())));
            graphics.SetEnvironmentLighting({0, 0, 1}, {0.8f, 0.7f, 0.6f}, 0.4f, {0.3f, 0.5f, 0.6f}, 0.5f);
            graphics.SetBasicShaders();
            context->PSGetShaderResources(0, 1, white.GetAddressOf());
            ASSERT_TRUE(white != nullptr);

            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = 64;
            td.ArraySize = td.MipLevels = 1;
            td.SampleDesc.Count = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &target)));
            ASSERT_TRUE(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &rtv)));
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &staging)));
            td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            td.CPUAccessFlags = 0;
            ComPtr<ID3D11Texture2D> depth;
            ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &depth)));
            ASSERT_TRUE(SUCCEEDED(device->CreateDepthStencilView(depth.Get(), nullptr, &dsv)));
            D3D11_RASTERIZER_DESC rs{};
            rs.FillMode = D3D11_FILL_SOLID;
            rs.CullMode = D3D11_CULL_NONE;
            rs.DepthClipEnable = TRUE;
            rs.MultisampleEnable = TRUE;
            ASSERT_TRUE(SUCCEEDED(device->CreateRasterizerState(&rs, &raster)));
            const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
            context->RSSetViewports(1, &viewport);
            context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());

            const std::string source = ScenePaint::StudioShaderSource();
            const auto vertex = CompileStudio(source, "StudioMeshVS", "vs_5_0");
            const auto pixel = CompileStudio(source, "StudioMeshPS", "ps_5_0");
            ASSERT_TRUE(SUCCEEDED(
                device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs)));
            ASSERT_TRUE(
                SUCCEEDED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ps)));
            const D3D11_INPUT_ELEMENT_DESC desc[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            ASSERT_TRUE(SUCCEEDED(
                device->CreateInputLayout(desc, 3, vertex->GetBufferPointer(), vertex->GetBufferSize(), &layout)));
            D3D11_SAMPLER_DESC sd{};
            sd.Filter = D3D11_FILTER_ANISOTROPIC;
            sd.MaxAnisotropy = 8;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            ASSERT_TRUE(SUCCEEDED(device->CreateSamplerState(&sd, &sampler)));
            studioFrame = Constants(sizeof(ScenePaint::StudioFrameConstants));
            studioObject = Constants(sizeof(ScenePaint::StudioObjectConstants));
            sceneFrame = Constants(sizeof(PerFrameConstants));
            sceneObject = Constants(sizeof(PerObjectConstants));
            studio = {vs.Get(),          ps.Get(),           layout.Get(), sampler.Get(),
                      studioFrame.Get(), studioObject.Get(), white.Get()};
        }

        void SetStudioMode(float mode, float sky)
        {
            ScenePaint::StudioFrameConstants constants{};
            XMStoreFloat4x4(&constants.ViewProj, XMMatrixTranspose(view * projection));
            constants.CameraPosAndMode = {camera.x, camera.y, camera.z, mode};
            constants.SunDirAndGrid = {0.48f, 0.76f, -0.44f, 0};
            constants.SkyZenith = constants.SkyHorizon = constants.GroundAbyss = {sky, sky, sky, 1};
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ASSERT_TRUE(SUCCEEDED(context->Map(studioFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)));
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(studioFrame.Get(), 0);
        }

        void Clear()
        {
            const float clear[4]{};
            context->ClearRenderTargetView(rtv.Get(), clear);
            context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        }

        Samples Read()
        {
            context->CopyResource(staging.Get(), target.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
            Samples pixels{};
            const auto* row = static_cast<const uint8_t*>(mapped.pData) + 24 * mapped.RowPitch;
            std::memcpy(pixels[0].data(), row + 16 * 4, 4);
            std::memcpy(pixels[1].data(), row + 48 * 4, 4);
            context->Unmap(staging.Get(), 0);
            return pixels;
        }

        std::vector<uint8_t> ReadBuffer(ID3D11Buffer* buffer)
        {
            D3D11_BUFFER_DESC desc{};
            buffer->GetDesc(&desc);
            std::vector<uint8_t> bytes(desc.ByteWidth);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> copy;
            ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &copy)));
            context->CopyResource(copy.Get(), buffer);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ASSERT_TRUE(SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
            std::memcpy(bytes.data(), mapped.pData, bytes.size());
            context->Unmap(copy.Get(), 0);
            return bytes;
        }

        void CheckStudioBindings(ID3D11ShaderResourceView* expectedTexture)
        {
            ComPtr<ID3D11RasterizerState> boundRaster;
            context->RSGetState(boundRaster.GetAddressOf());
            EXPECT_TRUE(boundRaster.Get() == raster.Get());
            ComPtr<ID3D11VertexShader> boundVS;
            ComPtr<ID3D11PixelShader> boundPS;
            ComPtr<ID3D11InputLayout> boundLayout;
            ComPtr<ID3D11SamplerState> boundSampler;
            context->VSGetShader(boundVS.GetAddressOf(), nullptr, nullptr);
            context->PSGetShader(boundPS.GetAddressOf(), nullptr, nullptr);
            context->IAGetInputLayout(boundLayout.GetAddressOf());
            context->PSGetSamplers(0, 1, boundSampler.GetAddressOf());
            EXPECT_TRUE(boundVS.Get() == vs.Get());
            EXPECT_TRUE(boundPS.Get() == ps.Get());
            EXPECT_TRUE(boundLayout.Get() == layout.Get());
            EXPECT_TRUE(boundSampler.Get() == sampler.Get());
            for (UINT slot = 0; slot < 2; ++slot)
            {
                ComPtr<ID3D11Buffer> vb, pb;
                context->VSGetConstantBuffers(slot, 1, vb.GetAddressOf());
                context->PSGetConstantBuffers(slot, 1, pb.GetAddressOf());
                auto* expected = slot == 0 ? studioFrame.Get() : studioObject.Get();
                EXPECT_TRUE(vb.Get() == expected && pb.Get() == expected);
            }
            for (UINT slot = 0; slot < 3; ++slot)
            {
                ComPtr<ID3D11ShaderResourceView> bound;
                context->PSGetShaderResources(slot, 1, bound.GetAddressOf());
                EXPECT_TRUE(bound.Get() == expectedTexture);
            }
        }
    };

    ScenePaint::StudioObjectConstants StudioObject()
    {
        ScenePaint::StudioObjectConstants obj{};
        XMStoreFloat4x4(&obj.World, XMMatrixIdentity());
        XMStoreFloat4x4(&obj.WorldInvTranspose, XMMatrixIdentity());
        obj.BaseColor = {0.4f, 0.5f, 0.8f, 1};
        obj.MaterialParams = {0.08f, 0.34f, 0, 0};
        return obj;
    }
} // namespace

TEST(Wave15SceneShading_SurfaceClassificationAndInvalidColors)
{
    MeshRenderer renderer;
    renderer.meshPath = "__spark_primitive_Sphere.obj";
    EXPECT_FALSE(ScenePaint::Surface(renderer).authored);
    renderer.materialPath = "Assets/Blue.json";
    EXPECT_TRUE(ScenePaint::Surface(renderer).authored);
    renderer.materialPath.clear();
    renderer.emissive = 0.25f;
    EXPECT_TRUE(ScenePaint::Surface(renderer).authored);
    renderer.emissive = -2;
    renderer.baseColorTint.x = 0.5f;
    EXPECT_TRUE(ScenePaint::Surface(renderer).authored);
    renderer.emissive = std::numeric_limits<float>::infinity();
    renderer.baseColorTint.y = std::numeric_limits<float>::quiet_NaN();
    const ScenePaint::Surface invalid(renderer);
    EXPECT_FALSE(invalid.authored);
    EXPECT_TRUE(invalid.tint.x == 1 && invalid.tint.y == 1 && invalid.emissive == 0);
    renderer.meshPath = "Assets/Pair.obj";
    renderer.baseColorTint = {2, 3, 4, 1};
    const ScenePaint::Surface imported(renderer);
    EXPECT_TRUE(imported.authored);
    const auto invalidProduct = imported.RangeColor({std::numeric_limits<float>::max(), 1, 1, 1});
    EXPECT_TRUE(invalidProduct.x == 1 && invalidProduct.y == 1 && invalidProduct.z == 1);
}

TEST(Wave15SceneShading_WarpMatchesGameAndRestoresStudio)
{
    SceneFiles files;
    files.Write();
    ShadingDevice d;
    World world;
    const EntityID entity = world.CreateEntity("Paint");
    auto& transform = world.AddComponent<Transform>(entity);
    auto& renderer = world.AddComponent<MeshRenderer>(entity);
    renderer.meshPath = "Assets/Pair.obj";
    renderer.baseColorTint = {0.55f, 0.65f, 0.45f, 1};
    renderer.emissive = 0.42f;
    Mesh* pair = d.cache.GetOrLoad(d.graphics, renderer.meshPath, files.project);
    ASSERT_TRUE(pair && !pair->IsPlaceholder() && pair->GetSubmeshes().size() == 2);
    const auto reference = [&]
    {
        d.Clear();
        const auto stats = Spark::RenderWorldBasic(world, d.graphics, d.cache, d.view, d.projection, files.project);
        ASSERT_TRUE(stats.drawn == 1 && stats.rejected == 0);
        return d.Read();
    };
    const Samples paintPixels = reference();
    ASSERT_TRUE(paintPixels[0][0] > 110 && paintPixels[1][1] > 120);
    ASSERT_TRUE(paintPixels[0][1] < 32 && paintPixels[1][0] < 32);

    Spark::WorldBasicRenderStats stats{};
    const ScenePaint::Surface paint(renderer);
    renderer.materialPath = "Assets/Blue.json";
    const Samples bluePixels = reference();
    ASSERT_TRUE(bluePixels[0][2] > bluePixels[0][0] && bluePixels[1][2] > bluePixels[1][1]);
    ScenePaint::Surface blue(renderer);
    blue.Resolve(renderer, d.graphics, d.cache, files.project, stats);
    ASSERT_TRUE(blue.albedo && blue.normal && blue.roughness && stats.rejected == 0);
    EXPECT_TRUE(blue.tiling.x == 2 && blue.tiling.y == 3);

    MeshRenderer primitive;
    primitive.meshPath = "__spark_primitive_Cube.obj";
    const ScenePaint::Surface plain(primitive);
    Mesh* cube = d.cache.GetOrLoad(d.graphics, primitive.meshPath, {});
    ASSERT_TRUE(cube && cube->GetIndexCount() != 0);

    renderer = primitive;
    renderer.baseColorTint = {0.16f, 0.35f, 0.5f, 1};
    transform.scale = {1.5f, 1.5f, 0.75f};
    const ScenePaint::Surface tintedCube(renderer);
    const Samples cubePixels = reference();
    ASSERT_TRUE(cubePixels[0][2] > cubePixels[0][0] && cubePixels[0][3] == 255);
    d.context->RSSetState(d.raster.Get());

    // Keep known game CBs bound before the pass. Restoring pointers alone cannot undo WRITE_DISCARD.
    const XMMATRIX identity = XMMatrixIdentity();
    d.graphics.SetBasicShaders();
    d.graphics.UpdateFrameConstants(identity, identity, {11, 12, 13});
    d.graphics.UpdateBasicConstants(identity, identity, identity, {0.1f, 0.2f, 0.3f, 1}, {4, 5}, 0.7f);
    ComPtr<ID3D11Buffer> gameObject, gameFrame;
    d.context->PSGetConstantBuffers(0, 1, gameObject.GetAddressOf());
    d.context->PSGetConstantBuffers(1, 1, gameFrame.GetAddressOf());
    ASSERT_TRUE(gameObject && gameFrame);
    const auto oldFrame = d.ReadBuffer(gameFrame.Get());
    const auto oldObject = d.ReadBuffer(gameObject.Get());

    for (const float sky : {0.08f, 0.7f})
    {
        d.SetStudioMode(0, sky);
        ScenePaint::MeshPass pass(d.graphics, d.studio, d.sceneFrame.Get(), d.sceneObject.Get(), d.view, d.projection,
                                  d.camera, true);
        ASSERT_TRUE(pass.UsesBasic(blue) && pass.UsesBasic(paint) && !pass.UsesBasic(plain));
        const auto drawStudio = [&]
        {
            d.Clear();
            auto obj = StudioObject();
            XMStoreFloat4x4(&obj.World, XMMatrixScaling(1.5f, 1.5f, 1.5f));
            ASSERT_TRUE(pass.DrawStudio(*cube, plain, obj));
            d.CheckStudioBindings(d.white.Get());
            return d.Read();
        };
        const auto drawBasic = [&](const ScenePaint::Surface& surface)
        {
            d.Clear();
            ASSERT_TRUE(pass.DrawBasic(*pair, identity, surface));
            return d.Read();
        };
        const auto before = drawStudio();
        ASSERT_TRUE(before[0][3] == 255 && before[0][2] > 0);
        EXPECT_TRUE(drawBasic(blue) == bluePixels);
        EXPECT_TRUE(drawBasic(paint) == paintPixels); // reset all 3 texture slots without switching shaders
        EXPECT_TRUE(drawBasic(blue) == bluePixels);
        d.Clear();
        ASSERT_TRUE(pass.UsesBasic(tintedCube));
        ASSERT_TRUE(pass.DrawBasic(*cube, transform.GetLocalMatrix(), tintedCube));
        EXPECT_TRUE(d.Read() == cubePixels);
        EXPECT_TRUE(drawStudio() == before);
        EXPECT_TRUE(drawBasic(paint) == paintPixels);
        pass.FinishMeshes(); // final authored draw must leave the grid and sprites on Studio frame b0
        d.CheckStudioBindings(nullptr);
    }

    // A rejected upload must not draw with stale constants or leak Basic bindings on an early exit.
    {
        ScenePaint::MeshPass interrupted(d.graphics, d.studio, d.sceneFrame.Get(), nullptr, d.view, d.projection,
                                         d.camera, true);
        d.Clear();
        EXPECT_FALSE(interrupted.DrawBasic(*pair, identity, blue));
        EXPECT_TRUE(d.Read() == Samples{});
    }
    d.CheckStudioBindings(nullptr);
    EXPECT_TRUE(d.ReadBuffer(gameFrame.Get()) == oldFrame);
    EXPECT_TRUE(d.ReadBuffer(gameObject.Get()) == oldObject);
    EXPECT_TRUE(d.graphics.GetFrameCameraPosition().x == 11 && d.graphics.GetFrameCameraPosition().z == 13);

    d.SetStudioMode(2, 0.5f);
    ScenePaint::MeshPass unlit(d.graphics, d.studio, d.sceneFrame.Get(), d.sceneObject.Get(), d.view, d.projection,
                               d.camera, false);
    EXPECT_FALSE(unlit.UsesBasic(paint));
    d.Clear();
    auto obj = StudioObject();
    ASSERT_TRUE(unlit.DrawStudio(*pair, paint, obj));
    const auto colors = d.Read();
    // Unlit returns exactly Kd * tint, independent of the checker, emissive, or sky.
    EXPECT_NEAR(static_cast<float>(colors[0][0]), 0.72f * 0.55f * 255, 1.0f);
    EXPECT_NEAR(static_cast<float>(colors[0][1]), 0.06f * 0.65f * 255, 1.0f);
    EXPECT_NEAR(static_cast<float>(colors[1][1]), 0.66f * 0.65f * 255, 1.0f);
    EXPECT_NEAR(static_cast<float>(colors[1][2]), 0.20f * 0.45f * 255, 1.0f);
    // All diagnostic modes share the Studio PS, even for authored materials.
    for (float mode : {1.0f, 3.0f, 4.0f})
    {
        d.SetStudioMode(mode, 0.5f);
        d.Clear();
        ASSERT_TRUE(unlit.DrawStudio(*pair, paint, obj));
        const auto diagnostic = d.Read();
        const auto& sample = diagnostic[0];
        ASSERT_TRUE(sample[3] == 255);
        if (mode == 1)
        {
            EXPECT_TRUE(sample[0] > 230 && sample[1] > 175 && sample[2] < 90);
        }
        else if (mode == 3)
        {
            EXPECT_TRUE(sample[0] >= 127 && sample[0] <= 128 && sample[2] == 0);
        }
        else
        {
            EXPECT_TRUE(sample[0] > 200 && sample[0] < 220 && sample[2] > sample[0]);
        }
    }
    unlit.FinishMeshes();
}
