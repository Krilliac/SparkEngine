// Production probe, meshlet, variant and bloom regressions. No mirrored implementations.
#include "TestFramework.h"
#include "Graphics/AdaptiveProbeVolumes.h"
#include "Graphics/BloomEffect.h"
#include "Graphics/DDGIProbeSystem.h"
#include "Graphics/MeshShaderPipeline.h"
#include "Graphics/PostProcessingTypes.h"
#include "Graphics/ShaderVariantSystem.h"
#include "Graphics/RHI/NullRHIDevice.h"
#include "Graphics/RHI/Vulkan/VulkanDevice.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <type_traits>
#include <vector>

namespace
{
    using namespace Spark::Graphics;
    namespace Rhi = Spark::RHI;
    constexpr float kHuge = std::numeric_limits<float>::max();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

    // The real CPU-backed Null RHI supplies storage, lifetime tracking and buffer writes.
    // Inject failure only at the selected allocation and observe uploads through its public interface.
    struct ProbeDevice final : Rhi::NullRHIDevice
    {
        std::string failName;
        Rhi::IRHIBuffer* config = nullptr;
        int writes = 0;

        ProbeDevice() { ASSERT_TRUE(Initialize({})); }
        ~ProbeDevice() override { Shutdown(); }

        std::unique_ptr<Rhi::IRHIBuffer> CreateBuffer(const Rhi::RHIBufferDesc& desc) override
        {
            if (!failName.empty() && desc.debugName == failName)
            {
                return nullptr;
            }
            auto result = NullRHIDevice::CreateBuffer(desc);
            if (desc.debugName == "APV_ConfigCB")
            {
                config = result.get();
            }
            return result;
        }

        void UpdateBuffer(Rhi::IRHIBuffer* buffer, const void* data, size_t size, size_t offset) override
        {
            ++writes;
            NullRHIDevice::UpdateBuffer(buffer, data, size, offset);
        }

        template <class T> T Read(Rhi::IRHIBuffer* buffer, size_t byteOffset)
        {
            ASSERT_TRUE(buffer != nullptr && byteOffset + sizeof(T) <= buffer->GetSize());
            const auto* mapped = static_cast<const unsigned char*>(MapBuffer(buffer));
            ASSERT_TRUE(mapped != nullptr);
            T value{};
            std::memcpy(&value, mapped + byteOffset, sizeof(T));
            UnmapBuffer(buffer);
            return value;
        }

        uint32_t UploadedBricks() { return Read<uint32_t>(config, 3 * sizeof(float)); }
    };

    DDGISettings UnitGrid()
    {
        DDGISettings settings;
        settings.countX = settings.countY = settings.countZ = 1;
        settings.hysteresis = 0.0f;
        return settings;
    }

    // A one-ray spherical Fibonacci pass points along positive X.
    constexpr DDGIRayResult kHit{1.0f, 2.0f, 0.5f, 1.0f, -1.0f, 0.0f, 0.0f};

    TEST(Wave13Lighting_DdgiRejectsInvalidGridWithoutReplacingLiveState)
    {
        DDGIProbeSystem grid;
        EXPECT_EQ(grid.GetProbeCount(), 0u);
        const auto settings = UnitGrid();
        ASSERT_TRUE(grid.Initialize(settings));
        grid.UpdateProbe(0, 0, 0, &kHit, 1);
        const auto before = grid.QueryIrradiance(0, 0, 0, 1, 0, 0);
        ASSERT_TRUE(before.r > 0.0f);
        auto bad = settings;
        bad.countX = bad.countY = 65536;
        EXPECT_FALSE(grid.Initialize(bad));
        bad = settings;
        bad.countZ = 0;
        EXPECT_FALSE(grid.Initialize(bad));
        bad = settings;
        bad.countX = 3;
        bad.spacingX = kHuge;
        EXPECT_FALSE(grid.Initialize(bad));
        for (float value : {0.0f, -1.0f, kNan, kInf})
        {
            bad = settings;
            bad.spacingY = value;
            EXPECT_FALSE(grid.Initialize(bad));
        }
        bad = settings;
        bad.originZ = kNan;
        EXPECT_FALSE(grid.Initialize(bad));
        bad = settings;
        bad.hysteresis = 1.01f;
        EXPECT_FALSE(grid.Initialize(bad));
        bad = settings;
        bad.relocationMaxOffset = -1.0f;
        EXPECT_FALSE(grid.Initialize(bad));
        EXPECT_EQ(grid.GetProbeCount(), 1u);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).r, before.r);
    }

    TEST(Wave13Lighting_DdgiSubMillimeterInterpolationPreservesBothBorders)
    {
        auto settings = UnitGrid();
        settings.countX = 2;
        settings.spacingX = 0.00025f;
        DDGIProbeSystem grid;
        ASSERT_TRUE(grid.Initialize(settings));
        grid.UpdateProbe(1, 0, 0, &kHit, 1);
        grid.UpdateProbeBorders();
        const float bright = grid.QueryIrradiance(settings.spacingX, 0, 0, 1, 0, 0).r;
        ASSERT_TRUE(bright > 0.0f);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).r, 0.0f);
        EXPECT_NEAR(grid.QueryIrradiance(settings.spacingX * 0.5f, 0, 0, 1, 0, 0).r, bright * 0.5f, 0.00001f);
        EXPECT_EQ(grid.QueryIrradiance(kHuge, 0, 0, kHuge, 0, 0).r, bright);
        EXPECT_EQ(grid.QueryIrradiance(kNan, 0, 0, 1, 0, 0).r, 0.0f);
        EXPECT_EQ(grid.QueryIrradiance(kHuge, 0, 0, 0, 0, 0).r, 0.0f);
    }

    TEST(Wave13Lighting_DdgiBadBatchRetainsHistoryAndMissClearsIt)
    {
        DDGIProbeSystem grid;
        ASSERT_TRUE(grid.Initialize(UnitGrid()));
        grid.UpdateProbe(0, 0, 0, &kHit, 1);
        const auto before = grid.QueryIrradiance(0, 0, 0, 1, 0, 0);
        ASSERT_TRUE(before.r > 0.0f && before.g > 0.0f);
        DDGIRayResult batch[]{kHit, kHit};
        batch[1].radianceG = kNan;
        grid.UpdateProbe(0, 0, 0, batch, 2);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).g, before.g);
        batch[1] = kHit;
        batch[1].hitDistance = kInf;
        grid.UpdateProbe(0, 0, 0, batch, 2);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).r, before.r);
        auto intense = kHit;
        intense.radianceR = kHuge;
        grid.UpdateProbe(0, 0, 0, &intense, 1);
        const auto hdr = grid.QueryIrradiance(0, 0, 0, 1, 0, 0);
        EXPECT_TRUE(std::isfinite(hdr.r) && hdr.r > before.r);
        DDGIRayResult miss{};
        grid.UpdateProbe(0, 0, 0, &miss, 1);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).r, 0.0f);
    }

    TEST(Wave13Lighting_DdgiRelocationUsesUnitNormalsAndSafeCoordinates)
    {
        DDGIProbeSystem grid;
        float x = 1, y = 2, z = 3;
        grid.GetProbePosition(0, 0, 0, x, y, z);
        EXPECT_TRUE(x == 0 && y == 0 && z == 0);
        ASSERT_TRUE(grid.Initialize(UnitGrid()));
        grid.RelocateProbe(0, 0, 0, 0.1f, 3, 4, 0);
        grid.RelocateProbe(0, 0, 0, -1, 1, 0, 0);
        grid.RelocateProbe(0, 0, 0, 0, kNan, 0, 0);
        grid.RelocateProbe(1, 0, 0, 0, 1, 0, 0);
        grid.GetProbePosition(0, 0, 0, x, y, z);
        EXPECT_NEAR(x, 0.3f, 0.00001f);
        EXPECT_NEAR(y, 0.4f, 0.00001f);
        grid.GetProbePosition(UINT32_MAX, 0, 0, x, y, z);
        EXPECT_TRUE(x == 0 && y == 0 && z == 0);
    }

    TEST(Wave13Lighting_DdgiGpuReplacementAndGridLifetime)
    {
        ProbeDevice device, foreign;
        const auto live = device.GetLiveResourceCount();
        DDGIProbeSystem grid;
        ASSERT_TRUE(grid.Initialize(UnitGrid()));
        ASSERT_TRUE(grid.CreateGPUResources(&device));
        auto* original = grid.GetProbeBuffer();
        ASSERT_TRUE(original != nullptr);
        EXPECT_EQ(original->GetSize(), DDGI_FLOATS_PER_PROBE * sizeof(float));
        grid.UpdateProbe(0, 0, 0, &kHit, 1);
        const int writes = foreign.writes;
        grid.UploadProbeDataToGPU(&foreign);
        EXPECT_EQ(foreign.writes, writes);
        grid.UploadProbeDataToGPU(&device);
        EXPECT_TRUE(device.Read<float>(original, 0) > 0.0f);
        device.failName = "DDGI_GridConfigCB";
        EXPECT_FALSE(grid.CreateGPUResources(&device));
        EXPECT_TRUE(grid.GetProbeBuffer() == original);
        EXPECT_EQ(device.GetLiveResourceCount(), live + 2u);
        ASSERT_TRUE(grid.Initialize(UnitGrid()));
        EXPECT_FALSE(grid.HasGPUResources());
        EXPECT_EQ(device.GetLiveResourceCount(), live);
        EXPECT_EQ(grid.QueryIrradiance(0, 0, 0, 1, 0, 0).r, 0.0f);
        device.failName.clear();
        ASSERT_TRUE(grid.CreateGPUResources(&device));
        grid.Shutdown();
        EXPECT_FALSE(grid.HasGPUResources());
        EXPECT_EQ(grid.GetProbeCount(), 0u);
        EXPECT_EQ(device.GetLiveResourceCount(), live);
    }

    TEST(Wave13Lighting_ApvSubdivisionPreservesBakedChildren)
    {
        AdaptiveProbeVolumes volume;
        ASSERT_TRUE(volume.Initialize({}));
        ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Medium));
        // Last octant collides. No earlier octant may be created before the conflict is detected.
        ASSERT_TRUE(volume.CreateBrick(1, 1, 1, BrickLOD::Fine));
        const float dc[APV_SH_COEFFICIENTS]{3};
        volume.SetProbeData({1, 1, 1, BrickLOD::Fine}, 0, 0, 0, dc, dc, dc);
        const auto baked = volume.SampleIrradiance(3, 3, 3, 0, 1, 0).r;
        ASSERT_TRUE(baked > 0);
        EXPECT_FALSE(volume.SubdivideBrick(0, 0, 0, BrickLOD::Medium));
        EXPECT_EQ(volume.GetLoadedBrickCount(), 2u);
        EXPECT_EQ(volume.SampleIrradiance(3, 3, 3, 0, 1, 0).r, baked);
    }

    TEST(Wave13Lighting_ApvStreamingFallsBackAndRefillsOnlyMissingChildren)
    {
        AdaptiveProbeVolumes volume;
        APVSettings settings;
        settings.streamingDistance = 3.0f;
        ASSERT_TRUE(volume.Initialize(settings));
        ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Medium));
        const float dc[APV_SH_COEFFICIENTS]{2};
        volume.SetProbeData({0, 0, 0, BrickLOD::Medium}, 3, 3, 3, dc, dc, dc);
        const auto original = volume.SampleIrradiance(5, 5, 5, 0, 1, 0).r;
        ASSERT_TRUE(original > 0);
        ASSERT_TRUE(volume.SubdivideBrick(0, 0, 0, BrickLOD::Medium));
        volume.SetProbeData({0, 0, 0, BrickLOD::Fine}, 0, 0, 0, dc, dc, dc);
        const float retained = volume.SampleIrradiance(0, 0, 0, 0, 1, 0).r;
        ASSERT_TRUE(retained > 0);
        volume.UpdateStreaming(1.5f, 1.5f, 1.5f);
        EXPECT_TRUE(volume.GetLoadedBrickCount() > 1 && volume.GetLoadedBrickCount() < 9);
        EXPECT_NEAR(volume.SampleIrradiance(5, 5, 5, 0, 1, 0).r, original, 0.00001f);
        ASSERT_TRUE(volume.SubdivideBrick(0, 0, 0, BrickLOD::Medium));
        EXPECT_EQ(volume.GetLoadedBrickCount(), 9u);
        EXPECT_EQ(volume.SampleIrradiance(0, 0, 0, 0, 1, 0).r, retained);
        EXPECT_NEAR(volume.SampleIrradiance(5, 5, 5, 0, 1, 0).r, original, 0.00001f);
        EXPECT_FALSE(volume.SubdivideBrick(0, 0, 0, BrickLOD::Medium));
    }

    TEST(Wave13Lighting_ApvStreamingRetainsAncestorsUntilLastChildLeaves)
    {
        AdaptiveProbeVolumes volume;
        APVSettings settings;
        settings.streamingDistance = 2.f;
        ASSERT_TRUE(volume.Initialize(settings));
        ASSERT_TRUE(volume.CreateBrick(-1, -1, -1, BrickLOD::Coarse));
        const float dc[APV_SH_COEFFICIENTS]{3.f};
        volume.SetProbeData({-1, -1, -1, BrickLOD::Coarse}, 0, 0, 0, dc, dc, dc);
        const auto fallback = volume.SampleIrradiance(-11, -11, -11, 0, 1, 0).r;
        ASSERT_TRUE(fallback > 0.f);
        ASSERT_TRUE(volume.SubdivideBrick(-1, -1, -1, BrickLOD::Coarse));
        ASSERT_TRUE(volume.SubdivideBrick(-1, -1, -1, BrickLOD::Medium));
        volume.SetProbeData({-1, -1, -1, BrickLOD::Fine}, 0, 0, 0, dc, dc, dc);
        const auto baked = volume.SampleIrradiance(-3, -3, -3, 0, 1, 0).r;
        ASSERT_TRUE(baked > 0.f);

        // Only the final fine octant's center is within two metres of the camera.
        volume.UpdateStreaming(-1.5f, -1.5f, -1.5f);
        ASSERT_EQ(volume.GetLoadedBrickCount(), 3u);
        EXPECT_NEAR(volume.SampleIrradiance(-11, -11, -11, 0, 1, 0).r, fallback, .00001f);
        ASSERT_TRUE(volume.SubdivideBrick(-1, -1, -1, BrickLOD::Coarse));
        ASSERT_TRUE(volume.SubdivideBrick(-1, -1, -1, BrickLOD::Medium));
        EXPECT_EQ(volume.GetLoadedBrickCount(), 17u);
        EXPECT_EQ(volume.SampleIrradiance(-3, -3, -3, 0, 1, 0).r, baked);
        volume.UpdateStreaming(-500.f, -500.f, -500.f);
        EXPECT_EQ(volume.GetLoadedBrickCount(), 0u);
    }

    TEST(Wave13Lighting_ApvConvolutionStaysFiniteForHdrAndZeroWeightCorners)
    {
        AdaptiveProbeVolumes volume;
        ASSERT_TRUE(volume.Initialize({}));
        ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Fine));
        const BrickID id{0, 0, 0, BrickLOD::Fine};
        const float dc[APV_SH_COEFFICIENTS]{1};
        const float hdr[APV_SH_COEFFICIENTS]{kHuge, kHuge};
        volume.SetProbeData(id, 0, 0, 0, dc, dc, dc);
        volume.SetProbeData(id, 1, 0, 0, hdr, dc, dc);
        EXPECT_NEAR(volume.SampleIrradiance(0, 0, 0, 0, 1, 0).r, 0.886227f, 0.00001f);
        const auto value = volume.SampleIrradiance(1, 0, 0, 0, 1, 0);
        EXPECT_TRUE(std::isfinite(value.r) && value.r > 1.0e37f);
        EXPECT_NEAR(value.g, 0.886227f, 0.00001f);
    }

    TEST(Wave13Lighting_ApvPackedOffsetsNormalizeAndClear)
    {
        ProbeDevice device;
        AdaptiveProbeVolumes volume;
        ASSERT_TRUE(volume.Initialize({}));
        ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Fine));
        ASSERT_TRUE(volume.CreateGPUResources(&device));
        auto* buffer = volume.GetBrickBuffer();
        ASSERT_TRUE(buffer != nullptr);
        EXPECT_EQ(buffer->GetStride(), 31u * sizeof(float));
        EXPECT_EQ(device.UploadedBricks(), 0u);
        std::array<float, APV_PROBES_PER_BRICK> distances{};
        std::array<float, 3 * APV_PROBES_PER_BRICK> normals{};
        distances.fill(1.0f);
        distances[0] = 0.0f;
        normals[0] = kHuge;
        const BrickID id{0, 0, 0, BrickLOD::Fine};
        const auto upload = [&]
        {
            volume.ApplyVirtualOffsets(id, distances.data(), normals.data());
            volume.UploadBrickDataToGPU(&device);
        };
        upload();
        EXPECT_EQ(device.UploadedBricks(), 1u);
        EXPECT_NEAR(device.Read<float>(buffer, 27 * sizeof(float)), 0.3f, 0.00001f);
        distances[0] = 1.0f;
        upload();
        EXPECT_EQ(device.Read<float>(buffer, 27 * sizeof(float)), 0.0f);
        EXPECT_EQ(device.Read<float>(buffer, 30 * sizeof(float)), 1.0f);
        distances[0] = normals[0] = 0.0f;
        upload();
        EXPECT_EQ(device.Read<float>(buffer, 30 * sizeof(float)), 0.0f);
        volume.UpdateStreaming(500, 500, 500);
        volume.UploadBrickDataToGPU(&device);
        EXPECT_EQ(device.UploadedBricks(), 0u);
        EXPECT_EQ(volume.GetGPUBrickCount(), 0u);
    }

    TEST(Wave13Lighting_ApvFailedGrowthRetainsTheLastUploadedFrame)
    {
        ProbeDevice device;
        const auto live = device.GetLiveResourceCount();
        AdaptiveProbeVolumes volume;
        ASSERT_TRUE(volume.Initialize({}));
        ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Fine));
        ASSERT_TRUE(volume.CreateGPUResources(&device));
        volume.UploadBrickDataToGPU(&device);
        auto* original = volume.GetBrickBuffer();
        ASSERT_EQ(device.UploadedBricks(), 1u);
        device.failName = "APV_ConfigCB";
        EXPECT_FALSE(volume.CreateGPUResources(&device));
        EXPECT_TRUE(volume.GetBrickBuffer() == original);
        EXPECT_EQ(device.GetLiveResourceCount(), live + 2u);
        for (int x = 1; x <= 256; ++x)
        {
            ASSERT_TRUE(volume.CreateBrick(x, 0, 0, BrickLOD::Fine));
        }
        device.failName = "APV_BrickData";
        volume.UploadBrickDataToGPU(&device);
        EXPECT_EQ(volume.GetGPUBrickCount(), 1u);
        EXPECT_EQ(device.UploadedBricks(), 1u);
        EXPECT_TRUE(volume.GetBrickBuffer() == original);
        device.failName.clear();
        volume.UploadBrickDataToGPU(&device);
        EXPECT_EQ(volume.GetGPUBrickCount(), 257u);
        EXPECT_EQ(device.UploadedBricks(), 257u);
        EXPECT_EQ(volume.GetBrickBuffer()->GetStride(), 31u * sizeof(float));
        EXPECT_TRUE(volume.GetBrickBuffer()->GetSize() >= 257u * APV_PROBES_PER_BRICK * 31 * sizeof(float));
        volume.Shutdown();
        EXPECT_EQ(device.GetLiveResourceCount(), live);
    }

    TEST(Wave13Lighting_MeshletBuilderRejectsImpossibleAndMalformedInputs)
    {
        auto& pipeline = MeshShaderPipeline::GetInstance();
        float vertices[]{0, 0, 0, 1, 0, 0, 0, 1, 0};
        uint32_t triangles[]{0, 1, 2, 1, 2, 3};
        EXPECT_TRUE(pipeline.BuildMeshlets(vertices, 3, triangles, 3, 2, 1).meshlets.empty());
        EXPECT_TRUE(pipeline.BuildMeshlets(vertices, 3, triangles, 3, 3, 0).meshlets.empty());
        EXPECT_TRUE(pipeline.BuildMeshlets(vertices, 3, triangles, 4).meshlets.empty());
        const auto malformed = pipeline.BuildMeshlets(vertices, 3, triangles, 6, 3, 1);
        EXPECT_TRUE(malformed.meshlets.empty() && malformed.primitiveIndices.empty());
        EXPECT_EQ(malformed.totalTriangles, 0u);
        vertices[5] = kNan;
        EXPECT_TRUE(pipeline.BuildMeshlets(vertices, 3, triangles, 3).meshlets.empty());
    }

    TEST(Wave13Lighting_MeshletPackedIndicesRoundTripPastByteBoundary)
    {
        auto& pipeline = MeshShaderPipeline::GetInstance();
        std::vector<uint32_t> triangles(258);
        std::iota(triangles.begin(), triangles.end(), 0u);
        triangles.insert(triangles.begin() + 255, {255u, 255u, 0u});
        std::vector<float> positions(258 * 3, 0.0f);
        for (size_t i = 0; i < 258; ++i)
        {
            positions[3 * i] = static_cast<float>(i);
        }
        const auto built = pipeline.BuildMeshlets(positions.data(), 258, triangles.data(),
                                                  static_cast<uint32_t>(triangles.size()), UINT32_MAX, UINT32_MAX);
        ASSERT_EQ(built.meshlets.size(), 2u);
        EXPECT_EQ(built.meshlets.front().vertexCount, 256u);
        ASSERT_EQ(built.groups.size(), 1u);
        size_t next = 0;
        for (const auto& m : built.meshlets)
        {
            ASSERT_TRUE(m.vertexCount <= 256);
            for (uint32_t i = 0; i < m.triangleCount; ++i)
            {
                const auto packed = built.primitiveIndices.at(m.triangleOffset + i);
                for (uint32_t lane = 0; lane < 3; ++lane)
                {
                    const auto local = (packed >> (8 * lane)) & 255u;
                    ASSERT_TRUE(local < m.vertexCount);
                    EXPECT_EQ(built.uniqueVertexIndices.at(m.vertexOffset + local), triangles.at(next++));
                }
            }
        }
        EXPECT_EQ(next, triangles.size());
    }

    TEST(Wave13Lighting_MeshletBoundsStayFiniteAtLargeCoordinates)
    {
        auto& pipeline = MeshShaderPipeline::GetInstance();
        const float vertices[]{kHuge, 0, 0, kHuge, 1.0e23f, 0, kHuge, 0, 1.0e23f};
        const uint32_t tri[]{0, 1, 2};
        const auto built = pipeline.BuildMeshlets(vertices, 3, tri, 3);
        ASSERT_EQ(built.groups.size(), 1u);
        ASSERT_EQ(built.meshlets.size(), 1u);
        const auto& group = built.groups.front();
        EXPECT_EQ(group.boundCenter[0], kHuge);
        EXPECT_TRUE(std::isfinite(group.boundRadius) && group.boundRadius > 0.0f);
        for (const auto index : tri)
        {
            const double dy = static_cast<double>(vertices[index * 3 + 1]) - group.boundCenter[1];
            const double dz = static_cast<double>(vertices[index * 3 + 2]) - group.boundCenter[2];
            EXPECT_TRUE(std::hypot(dy, dz) <= group.boundRadius);
        }
    }

    TEST(Wave13Lighting_ShaderBitBoundariesAreDefined)
    {
        ShaderVariantKey key;
        key.SetKeyword(63, true);
        for (const int index : {-1, 64, 127})
        {
            key.SetKeyword(index, true);
            EXPECT_FALSE(key.HasKeyword(index));
            key.SetKeyword(index, false);
            EXPECT_EQ(key.bits, 1ULL << 63);
        }
        ShaderVariantSystem variants;
        variants.Initialize();
        std::vector<int> indices(64);
        std::iota(indices.begin(), indices.end(), 0);
        EXPECT_EQ(variants.GetTotalVariantCount(indices), UINT64_MAX);
        indices.pop_back();
        EXPECT_EQ(variants.GetTotalVariantCount(indices), 1ULL << 63);
        EXPECT_EQ(variants.GetTotalVariantCount({0, 0, 1, -1, 64}), 4u);
    }

    TEST(Wave13Lighting_ShaderGroupRegistrationIsAtomicAtCapacity)
    {
        ShaderVariantSystem variants;
        variants.Initialize();
        ASSERT_EQ(variants.RegisterKeyword({"Only", "ONLY"}), 0);
        EXPECT_EQ(variants.RegisterKeyword({"Only", "REPLACEMENT"}), -1);
        EXPECT_EQ(variants.RegisterKeywordGroup({"Duplicate", {"X", "X"}, 0}), -1);
        EXPECT_EQ(variants.RegisterKeywordGroup({"Conflict", {"X", "Only"}, 0}), -1);
        EXPECT_EQ(variants.RegisterKeywordGroup({"Invalid", {"X", "Y"}, 2}), -1);
        EXPECT_EQ(variants.GetKeywordIndex("X"), -1);
        for (int i = 1; i < 63; ++i)
        {
            const auto name = "K" + std::to_string(i);
            ASSERT_EQ(variants.RegisterKeyword({name, name}), i);
        }
        EXPECT_EQ(variants.RegisterKeywordGroup({"Overflow", {"A", "B"}, 1}), -1);
        EXPECT_EQ(variants.GetKeywordCount(), 63);
        EXPECT_EQ(variants.GetKeywordIndex("A"), -1);
        ASSERT_EQ(variants.RegisterKeywordGroup({"Last", {"A"}, 0}), 63);
        EXPECT_EQ(variants.GetGlobalVariantKey().bits, 1ULL << 63);
        variants.Shutdown();
        EXPECT_EQ(variants.GetGlobalVariantKey().bits, 0u);
    }

    TEST(Wave13Lighting_VariantKeysRespectExclusiveChoicesAndMaterialPrecedence)
    {
        ShaderVariantSystem variants;
        variants.Initialize();
        ASSERT_EQ(variants.RegisterKeywordGroup({"GI", {"LOW", "HIGH", "ULTRA"}, 1}), 0);
        ASSERT_EQ(variants.RegisterKeyword({"FOG", "FOG", KeywordType::MultiCompile, true}), 3);
        ASSERT_EQ(variants.RegisterKeyword({"ANIM", "ANIM", KeywordType::DynamicBranch, true}), 4);
        EXPECT_TRUE(variants.IsGlobalKeywordEnabled("ANIM"));
        EXPECT_EQ(variants.GetGlobalVariantKey().bits, 0b1010u);
        variants.SetGlobalKeyword("ULTRA", true);
        EXPECT_FALSE(variants.IsGlobalKeywordEnabled("HIGH"));
        EXPECT_EQ(variants.GetGlobalVariantKey().bits, 0b1100u);
        const auto key = variants.ResolveVariantKey(0b10001u);
        EXPECT_EQ(key.bits, 0b1001u);
        EXPECT_EQ(variants.ResolveVariantKey(UINT64_MAX).bits, key.bits);
        EXPECT_EQ(variants.GetTotalVariantCount({0, 1, 2, 3, 4}), 8u);
        const auto defines = variants.GetDefinesForVariant(key);
        ASSERT_EQ(defines.size(), 2u);
        EXPECT_EQ(defines[0], std::string("LOW"));
        EXPECT_EQ(defines[1], std::string("FOG"));
        EXPECT_FALSE(variants.ShouldCompileVariant({3}, {}));
        EXPECT_FALSE(variants.ShouldCompileVariant(key, {"LOW"}));
        EXPECT_TRUE(variants.ShouldCompileVariant(key, {"HIGH"}));
    }

    TEST(Wave13Lighting_VariantWarmupNeverEnablesCompetingModes)
    {
        ShaderVariantSystem variants;
        variants.Initialize();
        ASSERT_EQ(variants.RegisterKeywordGroup({"GI", {"LOW", "HIGH"}, 0}), 0);
        ASSERT_EQ(variants.RegisterKeyword({"USED", "USED", KeywordType::ShaderFeature}), 2);
        ASSERT_EQ(variants.RegisterKeyword({"UNUSED", "UNUSED", KeywordType::ShaderFeature, true}), 3);
        const auto warmed = variants.GetWarmupVariants({"USED"});
        ASSERT_EQ(warmed.size(), 4u);
        bool high = false, used = false;
        for (const auto& key : warmed)
        {
            EXPECT_TRUE(variants.ShouldCompileVariant(key, {}));
            EXPECT_FALSE(key.HasKeyword(3));
            high |= key.HasKeyword(1);
            used |= key.HasKeyword(2);
        }
        EXPECT_TRUE(high && used);
    }

    TEST(Wave13Lighting_VulkanBindingsUseOneRepresentableRatePerSlot)
    {
        Rhi::RHIPipelineStateDesc desc;
        auto& elements = desc.inputLayout.elements;
        elements.resize(3);
        elements[1].byteOffset = 12;
        elements[2].inputSlot = 1;
        elements[2].perInstance = true;
        elements[2].instanceStepRate = 1;
        const auto valid = [&] { return Rhi::Vulkan::IsValidVertexInput(desc, 3, 2, 12, 24); };
        ASSERT_TRUE(valid());
        elements[2].instanceStepRate = 2;
        EXPECT_FALSE(valid());
        elements[2].instanceStepRate = 0;
        EXPECT_FALSE(valid());
        elements[2].instanceStepRate = 1;
        elements[1].instanceStepRate = 1;
        EXPECT_FALSE(valid());
        elements[1].perInstance = true;
        EXPECT_FALSE(valid());
        elements[1].inputSlot = 1;
        EXPECT_TRUE(valid());
        elements[1].byteOffset = 13;
        EXPECT_FALSE(valid());
    }

    TEST(Wave13Lighting_BloomTinyKneeUsesConsistentHardThreshold)
    {
        // Keep both headers in this translation unit to catch duplicate settings definitions.
        static_assert(!std::is_same_v<BloomEffectSettings, BloomSettings>);
        BloomEffectSettings settings;
        EXPECT_EQ(settings.clampMax, 65472.0f);
        EXPECT_EQ(settings.scatter, 0.7f);
        EXPECT_EQ(settings.maxIterations, 6);
        const BloomSettings pipelineSettings;
        EXPECT_EQ(pipelineSettings.iterations, 5);
        EXPECT_TRUE(pipelineSettings.highQuality);
        settings.threshold = 0.000001f;
        settings.softKnee = 0.5f;
        const auto hard = settings.ThresholdParameters();
        EXPECT_EQ(hard[0], settings.threshold);
        EXPECT_EQ(hard[1], 0.0f);
        EXPECT_EQ(hard[2], 0.0f);
        EXPECT_EQ(hard[3], 0.0f);
        settings.softKnee = 1.0f;
        const auto soft = settings.ThresholdParameters();
        ASSERT_TRUE(soft[1] > 0.0f);
        EXPECT_EQ(soft[2], 2.0f * soft[1]);
        EXPECT_NEAR(soft[1] * soft[3], 0.25f, 0.000001f);
    }

#ifdef SPARK_PLATFORM_WINDOWS
    TEST(Wave13Lighting_BloomWarpRebuildsChangedChainAndReadsBackLight)
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        ASSERT_TRUE(
            SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                        device.GetAddressOf(), nullptr, context.GetAddressOf())));
        constexpr UINT width = 32, height = 24;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const std::vector<std::array<float, 4>> pixels(width * height, {4.0f, 4.0f, 4.0f, 1.0f});
        D3D11_SUBRESOURCE_DATA data{pixels.data(), width * 4 * sizeof(float), 0};
        ComPtr<ID3D11Texture2D> input;
        ComPtr<ID3D11ShaderResourceView> srv;
        ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, &data, input.GetAddressOf())));
        ASSERT_TRUE(SUCCEEDED(device->CreateShaderResourceView(input.Get(), nullptr, srv.GetAddressOf())));

        BloomEffect bloom;
        auto& settings = bloom.GetSettings();
        EXPECT_EQ(settings.clampMax, 65472.0f);
        EXPECT_EQ(settings.scatter, 0.7f);
        settings.enabled = true;
        settings.threshold = 1.0f;
        settings.softKnee = 0;
        settings.maxIterations = 1;
        ASSERT_TRUE(bloom.Initialize(device.Get(), context.Get(), width, height));
        ComPtr<ID3D11ShaderResourceView> first(bloom.Execute(srv.Get()));
        ASSERT_TRUE(first.Get() != nullptr);
        settings.maxIterations = 3;
        auto* result = bloom.Execute(srv.Get());
        ASSERT_TRUE(result && result != first.Get());

        // Submit both chains before the first readback so mapping cannot serialize the rebuild.
        const auto checkLight = [&](ID3D11ShaderResourceView* view, int levels)
        {
            ComPtr<ID3D11Resource> output;
            ComPtr<ID3D11Texture2D> texture, staging;
            view->GetResource(output.GetAddressOf());
            ASSERT_TRUE(SUCCEEDED(output.As(&texture)));
            D3D11_TEXTURE2D_DESC outputDesc{};
            texture->GetDesc(&outputDesc);
            ASSERT_EQ(outputDesc.Width, width / 4);
            ASSERT_EQ(outputDesc.Height, height / 4);
            ASSERT_TRUE(outputDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
            outputDesc.BindFlags = 0;
            outputDesc.Usage = D3D11_USAGE_STAGING;
            outputDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&outputDesc, nullptr, staging.GetAddressOf())));
            context->CopyResource(staging.Get(), texture.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
            std::array<uint16_t, 4> texel{};
            std::memcpy(texel.data(), mapped.pData, sizeof(texel));
            context->Unmap(staging.Get(), 0);
            // A constant RGB of four minus a hard threshold of one gives three in every channel.
            if (texel[0] != 0x4200u || texel[1] != 0x4200u || texel[2] != 0x4200u || texel[3] != 0x3C00u)
                std::cerr << "Unexpected WARP bloom output for " << levels << " level(s)\n";
            EXPECT_EQ(texel[0], 0x4200u);
            EXPECT_EQ(texel[1], 0x4200u);
            EXPECT_EQ(texel[2], 0x4200u);
            EXPECT_EQ(texel[3], 0x3C00u);
        };
        checkLight(result, 3);
        checkLight(first.Get(), 1);
        bloom.Resize(0, 0);
        EXPECT_TRUE(bloom.Execute(srv.Get()) == nullptr);
        bloom.Resize(width, height);
        EXPECT_TRUE(bloom.Execute(srv.Get()) != nullptr);
        bloom.Shutdown();
        EXPECT_TRUE(bloom.Execute(srv.Get()) == nullptr);
    }
#endif
} // namespace
