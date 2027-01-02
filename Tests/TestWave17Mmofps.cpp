// Production overview, material import and sign-in layout. No network, graphics device or account required.
#include "TestFramework.h"
#include "Engine/ECS/Components.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include <Spark/IEngineContext.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/Version.h>

#include "../GameModules/SparkGameMMOFPS/Source/UI/TFLoginLayout.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <utility>

namespace Wave17Arrival
{
    using Bridge = Spark::NativeDiagnostics;
    using Stage = Terrafront::TFOutpostShowcase;

    class Context final : public Spark::IEngineContext
    {
      public:
        explicit Context(::World* world, bool headless = false) : currentWorld(world), isHeadless(headless) {}

        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        ::AudioEngine* GetAudio() override { return nullptr; }
        const ::AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        ::World* GetWorld() override { return currentWorld; }
        const ::World* GetWorld() const override { return currentWorld; }
        bool IsHeadless() const override { return isHeadless; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }

        ::World* currentWorld = nullptr;
        bool isHeadless = false;
    };

    // Project the exported ferry using the same Y-up, left-handed overview and vertical FOV as ComputeViewProj.
    // A 16:10 panel at 100% is the narrowest docked view. Check the entire silhouette, including the swept fins.
    void CheckFraming(World& world, uint32_t id, double time, const Spark::Graphics::Detail::OBJStaticMeshData& mesh)
    {
        using namespace Terrafront;
        const auto layout = TFLoginLayout::ComputeOnboarding(0, 0, 1600, 1000, 1, true);
        ASSERT_TRUE(layout.docked);
        float pos[3]{}, rot[3]{}, scale[3]{};
        ASSERT_TRUE(Bridge::WorldGetTransform(world, id, pos, rot, scale));
        DirectX::XMFLOAT3 eye{}, target{};
        Stage::ComputeOverviewPose(time, eye, target);
        using namespace DirectX;
        const auto model = XMMatrixScaling(scale[0], scale[1], scale[2]) *
                           XMMatrixRotationRollPitchYaw(XMConvertToRadians(rot[0]), XMConvertToRadians(rot[1]),
                                                        XMConvertToRadians(rot[2])) *
                           XMMatrixTranslation(pos[0], pos[1], pos[2]);
        const auto view = XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&target), XMVectorSet(0, 1, 0, 0));
        const auto proj =
            XMMatrixPerspectiveFovLH(XMConvertToRadians(OutpostShowcaseDetail::OverviewFov), 1.6f, 0.3f, 6000.0f);
        const auto mvp = model * view * proj;
        float left = 1600, right = 0;
        for (const auto& vertex : mesh.vertices)
        {
            const auto& p = vertex.position;
            const auto screen = XMVector3TransformCoord(XMVectorSet(p[0], p[1], p[2], 1), mvp);
            const float x = 800.0f * (1.0f + XMVectorGetX(screen));
            ASSERT_TRUE(std::isfinite(x) && std::abs(XMVectorGetY(screen)) < 1.0f);
            ASSERT_TRUE(XMVectorGetZ(screen) > 0 && XMVectorGetZ(screen) < 1);
            left = (std::min)(left, x);
            right = (std::max)(right, x);
        }
        EXPECT_GT(left, layout.panel.x + layout.panel.w + 16.0f);
        EXPECT_LT(right, 1592.0f);
        EXPECT_GT(right - left, 350.0f);
    }
} // namespace Wave17Arrival

TEST(Wave17MMOFPS_LiveArrivalImportsMaterialsAndFramesTheFerryAcrossTheCameraCycle)
{
    using namespace Wave17Arrival;
    World world;
    Context ctx(&world);
    Stage stage;
    stage.Sync(&ctx, true, 0, true);
    const auto arrival = Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_");
    ASSERT_EQ(arrival.size(), size_t{3});
    const auto count = stage.EntityCount();
    Spark::Graphics::Detail::OBJStaticMeshData ferry;
    uint32_t carrier = UINT32_MAX;
    std::set<std::string> paths;
    for (const uint32_t id : arrival)
    {
        ASSERT_TRUE(stage.IsArrivalEntity(world, id));
        std::string mesh, material, error;
        float tint[4]{}, glow = 0;
        bool visible = false, shadow = true;
        ASSERT_TRUE(Bridge::WorldGetMeshProperties(world, id, mesh, material, tint, glow, visible, shadow));
        EXPECT_TRUE(visible && !shadow && material.empty() && glow > 0);
        for (const float color : tint)
        {
            EXPECT_NEAR(color, 1.0f, 0.0001f);
        }
        EXPECT_TRUE(paths.insert(mesh).second);
        float p[3]{}, r[3]{}, s[3]{};
        ASSERT_TRUE(Bridge::WorldGetTransform(world, id, p, r, s));
        EXPECT_TRUE(Terrafront::TFTravel_IsOnSharedPad(p[0], p[2]));
        for (const auto& pad : Terrafront::kTFSanctuarySpawnPads)
        {
            EXPECT_GT(std::hypot(p[0] - pad[0], p[2] - pad[1]), 18.0f);
        }
        Spark::Graphics::Detail::OBJStaticMeshData imported;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / mesh,
                                                               imported, error));
        ASSERT_FALSE(imported.vertices.empty());
        std::set<std::array<float, 3>> palette;
        size_t covered = 0;
        for (const auto& group : imported.submeshes)
        {
            EXPECT_GE(group.materialId, 0);
            EXPECT_EQ(static_cast<size_t>(group.indexStart), covered);
            EXPECT_GT(group.indexCount, 0u);
            covered += group.indexCount;
            palette.insert(group.diffuseColor);
        }
        EXPECT_EQ(covered, imported.indices.size());
        EXPECT_GE(palette.size(), size_t{8});
        if (mesh == "Assets/Models/MMOFPS/Relay/meridian.obj")
        {
            carrier = id;
            ferry = std::move(imported);
        }
    }
    EXPECT_TRUE(paths.contains("Assets/Models/MMOFPS/Relay/highline.obj"));
    EXPECT_TRUE(paths.contains("Assets/Models/MMOFPS/Relay/apron.obj"));
    ASSERT_NE(carrier, UINT32_MAX);
    float low = 100, high = 0;
    for (int i = 0; i <= 24; ++i)
    {
        const double t = 78.53981633974483 * i / 24.0;
        stage.Sync(&ctx, true, t, true);
        EXPECT_EQ(stage.OwnedEntityCount(), count);
        float p[3]{}, r[3]{}, s[3]{};
        ASSERT_TRUE(Bridge::WorldGetTransform(world, carrier, p, r, s));
        low = (std::min)(low, p[1]);
        high = (std::max)(high, p[1]);
        CheckFraming(world, carrier, t, ferry);
    }
    EXPECT_GT(high - low, 0.6f);
    stage.Sync(&ctx, true, std::numeric_limits<double>::infinity(), true);
    CheckFraming(world, carrier, 0.0, ferry);
    stage.Clear();
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave17MMOFPS_ArrivalUsesOnlyTheOwnedOverviewAndLeavesThePlayableKitIntact)
{
    using namespace Wave17Arrival;
    World world;
    Context ctx(&world);
    Stage stage;
    stage.Sync(&ctx, true, 0, false);
    const auto permanent = stage.OwnedEntityCount();
    const auto pad = Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Outpost_KitVehiclePad");
    ASSERT_EQ(pad.size(), size_t{1});
    EXPECT_TRUE(Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_").empty());
    stage.Sync(&ctx, true, 1, true);
    const auto first = Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_");
    ASSERT_EQ(first.size(), size_t{3});
    EXPECT_EQ(stage.OwnedEntityCount(), permanent + first.size());
    EXPECT_FALSE(stage.IsArrivalEntity(world, pad.front()));
    stage.Sync(&ctx, true, 2, false);
    for (const auto id : first)
    {
        EXPECT_FALSE(Bridge::WorldIsEntityValid(world, id));
    }
    EXPECT_TRUE(Bridge::WorldIsEntityValid(world, pad.front()));
    EXPECT_EQ(stage.OwnedEntityCount(), permanent);
    stage.Sync(&ctx, true, 3, true);
    const float origin[3]{};
    const auto host = Bridge::WorldCreateCameraEntity(world, "Host", origin, origin, 70.0f, 0.1f, 1000.0f, true);
    ASSERT_NE(host, UINT32_MAX);
    stage.Sync(&ctx, true, 4, true);
    EXPECT_EQ(stage.CameraEntity(), UINT32_MAX);
    EXPECT_TRUE(Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_").empty());
    EXPECT_TRUE(Bridge::WorldIsEntityValid(world, host));
    Bridge::WorldDestroyEntity(world, host);
    stage.Sync(&ctx, true, 5, true);
    EXPECT_EQ(stage.OwnedEntityCount(), permanent + size_t{3});
    ctx.isHeadless = true;
    stage.Sync(&ctx, true, 6, true);
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
    ctx.isHeadless = false;
    stage.Sync(&ctx, false, 7, true);
    EXPECT_EQ(world.GetEntityCount(), size_t{0});
}

TEST(Wave17MMOFPS_TransferredFerryIsNeverAnimatedHiddenOrDestroyedByTheOldStage)
{
    using namespace Wave17Arrival;
    World world;
    Context ctx(&world);
    Stage stage;
    stage.Sync(&ctx, true, 0, true);
    const auto ferry = Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_Meridian");
    ASSERT_EQ(ferry.size(), size_t{1});
    const auto id = ferry.front();
    auto alive = std::make_shared<bool>(true);
    const auto token = Bridge::WorldCreateLifetimeToken(alive);
    Bridge::WorldAttachOwnerProbe(world, id, UINT64_MAX, token);
    const float pos[3]{1, 2, 3}, rot[3]{}, scale[3]{1, 1, 1};
    Bridge::WorldSetTransform(world, id, pos, rot, scale);
    stage.Sync(&ctx, true, 6, true);
    EXPECT_FALSE(stage.IsArrivalEntity(world, id));
    EXPECT_EQ(Bridge::WorldFindEntitiesByNamePrefix(world, "TF_Arrival_Meridian").size(), size_t{1});
    stage.Sync(&ctx, true, 7, false);
    stage.Clear();
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    float p[3]{}, r[3]{}, s[3]{};
    ASSERT_TRUE(Bridge::WorldGetTransform(world, id, p, r, s));
    EXPECT_NEAR(p[1], 2.0f, 0.0001f);
    EXPECT_TRUE(Bridge::WorldIsOwnedByNonce(world, id, UINT64_MAX));
    Bridge::WorldDestroyEntity(world, id);
}

TEST(Wave17MMOFPS_DockingRetainsLanAndPasswordMetricsWithViewportOffsetsAndDpi)
{
    using namespace Terrafront::TFLoginLayout;
    for (const float scale : {1.0f, 1.5f, 2.0f})
    {
        const float x = -160.0f, y = 81.0f, w = 1264.0f * scale, h = 681.0f * scale;
        const auto auth = ComputeOnboarding(x, y, w, h, scale, true);
        const auto select = ComputeOnboarding(x, y, w, h, scale, false);
        ASSERT_TRUE(auth.docked);
        EXPECT_FALSE(select.docked);
        EXPECT_GT(auth.panel.x, x);
        EXPECT_LE(auth.panel.x + auth.panel.w, x + 0.5f * w);
        EXPECT_NEAR(select.panel.x, x + (w - select.panel.w) * 0.5f, 0.001f);
        const auto original = ComputeSignInForm(ComputePanel(x, y, w, h, scale), scale, 26.0f * scale);
        const auto form = ComputeSignInForm(auth.panel, scale, 26.0f * scale);
        EXPECT_NEAR(form.fieldW, original.fieldW, 0.001f);
        EXPECT_NEAR(form.passphraseInputY, original.passphraseInputY, 0.001f);
        EXPECT_TRUE(form.showLan);
        EXPECT_LE(form.lanListY + form.lanListH, form.buttonY);
        EXPECT_NEAR(form.lanListH, original.lanListH, 0.001f);
        EXPECT_GT(form.buttonW, 160.0f * scale);
    }
    for (const float scale : {1.0f, 1.5f, 2.0f})
    {
        const auto compact = ComputeOnboarding(8, 12, 960, 720, scale, true);
        EXPECT_FALSE(compact.docked);
        EXPECT_NEAR(compact.panel.x + compact.panel.w * 0.5f, 488.0f, 0.001f);
    }
    EXPECT_FALSE(ComputeOnboarding(0, 0, 1280, 720, 2, true).docked);
}

TEST(Wave17MMOFPS_CompactHighDpiKeepsSubmitReachableWithoutOverdrawingTheLanList)
{
    using namespace Terrafront::TFLoginLayout;
    for (const float width : {320.0f, 640.0f})
    {
        const auto panel = ComputePanel(18.0f, 42.0f, width, 420.0f, 2.0f);
        const auto canvas = ComputeSignInCanvas(panel, 2.0f, 38.0f, 28.0f);
        ASSERT_TRUE(canvas.scroll);
        EXPECT_GT(canvas.height, panel.h);
        const auto form = ComputeSignInForm({0, 0, canvas.width, panel.h}, 2.0f, 38.0f);
        EXPECT_FALSE(form.showLan);
        EXPECT_GE(form.buttonW, 240.0f);
        EXPECT_LE(form.buttonY + form.buttonH, canvas.height);
        EXPECT_LE(form.fieldX + 2.0f * form.buttonW + form.buttonGap, canvas.width);
    }
    const auto panel = ComputePanel(0, 0, 1280, 720, 2);
    EXPECT_FALSE(ComputeSignInCanvas(panel, 2, 38, 28).scroll);
}
