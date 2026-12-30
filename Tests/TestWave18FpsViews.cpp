/**
 * @file TestWave18FpsViews.cpp
 * @brief First-person projection, the shipped OBJ palettes and the actual Basic draw on WARP.
 */
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameFPS/Source/Game/FPSPalette.h"
#include "../GameModules/SparkGameFPS/Source/Game/FPSTrainingKitPlacements.h"
#include "../GameModules/SparkGameFPS/Source/Game/FPSWeaponView.h"
#ifdef _WIN32
#include "Graphics/GraphicsEngine.h"
#endif

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace
{
    namespace Sight = SparkFPS::WeaponView;
    namespace Palette = SparkFPS::Palette;
    using SparkEditor::WeaponType;
    using namespace DirectX;

    std::filesystem::path VoltAsset(const wchar_t* path)
    {
#if defined(_WIN32) && defined(SPARK_TEST_SOURCE_DIR_WIDE)
        return std::filesystem::path(SPARK_TEST_SOURCE_DIR_WIDE) / "Assets" / path;
#else
        return std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Assets" / path;
#endif
    }

    XMFLOAT3 InView(const XMMATRIX& transform, float x, float y, float z)
    {
        XMFLOAT3 result{};
        XMStoreFloat3(&result, XMVector3TransformCoord(XMVectorSet(x, y, z, 1.0f), transform));
        return result;
    }
} // namespace

TEST(Wave18FpsViews_ActiveLoadoutsUseTheirOwnModelsWithoutSparseIndexing)
{
    using F = Sight::Family;
    EXPECT_TRUE(Sight::Select(WeaponType::ASSAULT_RIFLE) == F::Carbine);
    EXPECT_TRUE(Sight::Select(WeaponType::RIFLE) == F::Carbine);
    EXPECT_TRUE(Sight::Select(WeaponType::SUBMACHINE_GUN) == F::Compact);
    EXPECT_TRUE(Sight::Select(WeaponType::PISTOL) == F::Sidearm);
    EXPECT_TRUE(Sight::Select(WeaponType::SHOTGUN) == F::Scatter);
    EXPECT_TRUE(Sight::Select(WeaponType::SNIPER_RIFLE) == F::Marksman);
    EXPECT_TRUE(Sight::Select(WeaponType::MACHINE_GUN) == F::Rotary);
    EXPECT_TRUE(Sight::Select(WeaponType::MINIGUN) == F::Rotary);
    EXPECT_TRUE(Sight::Select(WeaponType::ROCKET_LAUNCHER) == F::Launcher);
    EXPECT_TRUE(Sight::Select(WeaponType::GRENADE_LAUNCHER) == F::Launcher);
    EXPECT_TRUE(Sight::Select(WeaponType::CUSTOM_2) == F::Sidearm);
    EXPECT_TRUE(Sight::Select(WeaponType::COUNT) == F::Sidearm);
    EXPECT_TRUE(Sight::Select(static_cast<WeaponType>(-1)) == F::Sidearm);
}

TEST(Wave18FpsViews_ActualSpawnAndRolledCameraRetainTheirSightLine)
{
    const auto verify = [](const XMMATRIX& view, float aspect)
    {
        const XMMATRIX scene = XMMatrixPerspectiveFovLH(XM_PIDIV2, aspect, 0.1f, 1000.0f);
        const XMMATRIX projection = Sight::Projection(scene);
        const auto hip = Sight::World(view, {}) * view;
        const auto origin = InView(hip, 0, 0, 0);
        EXPECT_NEAR(origin.x, 0.19f, 0.0001f);
        EXPECT_NEAR(origin.y, -0.198f, 0.0001f);
        EXPECT_NEAR(origin.z, 0.435f, 0.0001f);
        const auto aim = Sight::World(view, {1, 0, 0, 1.3f, 7}) * view * projection;
        const auto center = InView(aim, 0, 0.112f, 0.025f);
        const auto edge = InView(aim, 0.03f, 0.112f, 0.025f);
        const auto top = InView(aim, 0, 0.142f, 0.025f);
        EXPECT_NEAR(center.x, 0.0f, 0.0001f);
        EXPECT_NEAR(center.y, 0.0f, 0.0001f);
        EXPECT_GT(edge.x, 0.01f);
        EXPECT_NEAR(edge.x * aspect, top.y, 0.0002f);
        EXPECT_GT(center.z, 0.0f);
        EXPECT_LT(center.z, 0.035f);
        EXPECT_LT(center.z, InView(aim, 0, 0.112f, 0.32f).z);
        EXPECT_LT(center.z, InView(scene, 0, 0, 0.11f).z);
    };
    verify(XMMatrixTranslation(0, -2, 20), 1264.0f / 681.0f);
    const auto pose = XMMatrixRotationRollPitchYaw(1.45f, 2.74f, -0.42f) * XMMatrixTranslation(35, 9, -72);
    verify(XMMatrixInverse(nullptr, pose), 4.0f / 3.0f);
    verify(XMMatrixRotationX(XM_PIDIV2), 0.75f);
}

TEST(Wave18FpsViews_RecoilReloadAndStrideHaveDistinctReversibleMotion)
{
    const float half = Sight::ApproachAim(0, true, 0.05f);
    EXPECT_GT(half, 0.4f);
    EXPECT_LT(half, 0.7f);
    EXPECT_NEAR(Sight::ApproachAim(half, true, 0.05f), Sight::ApproachAim(0, true, 0.1f), 0.00001f);
    EXPECT_LT(Sight::ApproachAim(half, false, 0.2f), 0.03f);
    EXPECT_EQ(Sight::ApproachAim(half, true, -1), half);
    const auto view = XMMatrixIdentity();
    const auto muzzle = [&](const Sight::Motion& motion) { return InView(Sight::World(view, motion), 0, 0, 0.5f); };
    const auto rest = muzzle({});
    const auto fired = muzzle({0, 1, 0, 0, 0});
    EXPECT_GT(fired.y, rest.y + 0.02f);
    EXPECT_LT(fired.z, rest.z - 0.03f);
    const auto reload = muzzle({0, 0, 0.5f, 0, 0});
    EXPECT_LT(reload.x, rest.x - 0.06f);
    EXPECT_LT(reload.y, rest.y - 0.05f);
    EXPECT_NEAR(muzzle({0, 0, 1, 0, 0}).x, rest.x, 0.0001f);
    EXPECT_GT(muzzle({0, 0, 0, XM_PIDIV2, 6}).x, rest.x + 0.006f);
    EXPECT_NEAR(muzzle({0, 0, 0, XM_PIDIV2, 0}).x, rest.x, 0.0001f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_NEAR(muzzle({nan, nan, nan, nan, nan}).y, rest.y, 0.0001f);
}

TEST(Wave18FpsViews_EveryInstalledPaletteHasContiguousColoredRanges)
{
    namespace Obj = Spark::Graphics::Detail;
    auto inspect = [](const wchar_t* path, bool weapon)
    {
        Obj::OBJStaticMeshData data;
        std::string error;
        ASSERT_TRUE(Obj::LoadOBJStaticMesh(VoltAsset(path), data, error));
        ASSERT_TRUE(!data.vertices.empty() && !data.indices.empty());
        std::set<std::array<float, 3>> colors;
        std::size_t cursor = 0;
        for (const auto& group : data.submeshes)
        {
            ASSERT_TRUE(group.materialId >= 0 && group.indexCount > 0);
            EXPECT_EQ(group.indexStart, cursor);
            cursor += group.indexCount;
            colors.insert(group.diffuseColor);
        }
        EXPECT_EQ(cursor, data.indices.size());
        EXPECT_GT(colors.size(), std::size_t{1});
        if (!weapon)
        {
            return;
        }

        bool hasOptic = false;
        bool clipped = false;
        for (const auto& vertex : data.vertices)
        {
            const auto& p = vertex.position;
            hasOptic |= p[1] > 0.148f && std::abs(p[0]) < 0.013f;
            clipped |= p[2] + 0.387f - 0.043f < 0.025f;
        }
        EXPECT_TRUE(hasOptic);
        EXPECT_FALSE(clipped);
    };

    std::set<std::wstring> weapons;
    for (const auto* path : Sight::Models)
    {
        ASSERT_TRUE(weapons.insert(path).second);
        inspect(path, true);
    }
    inspect(Palette::Range, false);
    std::set<std::wstring> training;
    for (const auto& entry : SparkFPS::TrainingKitPlacements)
    {
        ASSERT_TRUE(Palette::IsKit(entry.model));
        if (training.insert(entry.model).second)
        {
            inspect(entry.model, false);
        }
    }
    EXPECT_FALSE(Palette::IsKit(L"Models/building_small.obj"));
}

#ifdef _WIN32
TEST(Wave18FpsViews_WarpReadsTheOpenSightOverADepthWritingWall)
{
    using Microsoft::WRL::ComPtr;
    constexpr unsigned width = 256;
    constexpr unsigned height = 144;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                            &device, nullptr, &context)));
    GraphicsEngine graphics;
    ASSERT_TRUE(SUCCEEDED(graphics.InitializeFromDevice(device.Get(), context.Get())));
    graphics.SetEnvironmentLighting({0, 0, 1}, {1, 1, 1}, 0.35f, {1, 1, 1}, 0.48f);
    Spark::NativeGraphics renderer(graphics);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.ArraySize = td.MipLevels = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, readback, depth;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &target)));
    ASSERT_TRUE(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &rtv)));
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &readback)));
    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    td.CPUAccessFlags = 0;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &depth)));
    ASSERT_TRUE(SUCCEEDED(device->CreateDepthStencilView(depth.Get(), nullptr, &dsv)));
    const D3D11_VIEWPORT viewport{0, 0, width, height, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());

    const auto view = XMMatrixTranslation(0, -2, 20);
    const auto scene = XMMatrixPerspectiveFovLH(XM_PIDIV2, 16.0f / 9.0f, 0.1f, 1000.0f);
    renderer.UpdateFrameConstants(view, scene, {0, 2, -20});
    Mesh wall;
    ASSERT_TRUE(SUCCEEDED(wall.Initialize(device.Get(), context.Get())));
    ASSERT_TRUE(SUCCEEDED(wall.CreateCube(1.0f)));
    const XMMATRIX wallWorld = XMMatrixScaling(2.0f, 2.0f, 0.05f) * XMMatrixTranslation(0, 2, -19.8f);
    using Pixel = std::array<std::uint8_t, 4>;
    const auto capture = [&](Mesh& mesh, const Sight::Motion& motion)
    {
        const float clear[4] = {0, 0, 0, 1};
        context->ClearRenderTargetView(rtv.Get(), clear);
        context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        {
            Palette::SceneTargets targets(context.Get());
            // Draw a world-space obstruction closer than the nominal sight.
            renderer.SetBasicShaders();
            renderer.SetBasicDepthMode(Spark::NativeBasicDepthMode::Default);
            renderer.UpdateBasicConstants(wallWorld, view, scene, {1, 0, 1, 1}, {1, 1}, 0.60f);
            wall.Render(context.Get());
            // Reproduce the final post-processing pass detaching the DSV and changing viewport.
            context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            const D3D11_VIEWPORT thumbnail{0, 0, 8, 8, 0, 1};
            context->RSSetViewports(1, &thumbnail);
        }
        ComPtr<ID3D11DepthStencilView> restored;
        context->OMGetRenderTargets(0, nullptr, restored.GetAddressOf());
        ASSERT_TRUE(restored.Get() == dsv.Get());
        Palette::Draw(renderer, mesh, context.Get(), Sight::World(view, motion), view, Sight::Projection(scene), 0.13f);
        context->CopyResource(readback.Get(), target.Get());
        std::vector<Pixel> pixels(width * height);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
        for (unsigned y = 0; y < height; ++y)
        {
            const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch;
            std::memcpy(pixels.data() + y * width, row, width * sizeof(Pixel));
        }
        context->Unmap(readback.Get(), 0);
        return pixels;
    };

    for (const auto* path : Sight::Models)
    {
        Mesh mesh;
        ASSERT_TRUE(SUCCEEDED(mesh.Initialize(device.Get(), context.Get())));
        ASSERT_TRUE(mesh.LoadFromFile(VoltAsset(path).wstring()));
        ASSERT_TRUE(mesh.GetSubmeshes().size() >= 3);
        const auto aimed = capture(mesh, {1, 0, 0, 0, 0});
        const auto hip = capture(mesh, {});
        unsigned optic = 0;
        unsigned moved = 0;
        bool open = true;
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const auto& color = aimed[y * width + x];
                const int dx = static_cast<int>(x) - static_cast<int>(width / 2);
                const int dy = static_cast<int>(y) - static_cast<int>(height / 2);
                if (std::abs(dx) <= 3 && std::abs(dy) <= 3)
                {
                    open &= color[0] > 130 && color[1] < 10 && color[2] > 130;
                }
                if (std::abs(dx) <= 24 && std::abs(dy) <= 24 && color[0] + 35 < color[1] && color[2] > 110)
                {
                    ++optic;
                }
                if (color != hip[y * width + x])
                {
                    ++moved;
                }
            }
        }
        EXPECT_TRUE(open);
        EXPECT_GT(optic, 12u);
        EXPECT_GT(moved, 350u);
    }
}
#endif
