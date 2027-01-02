/**
 * @file AdaptiveProbeVolumes.cpp
 * @brief Implementation of brick-based hierarchical probe volumes
 *
 * Moves method bodies out of AdaptiveProbeVolumes.h to reduce header
 * compilation cost. Provides brick creation, subdivision, virtual offset
 * application, camera-based streaming, and trilinear SH sampling.
 */

#include "AdaptiveProbeVolumes.h"
#include "ProbeMath.h"
#include "Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace Spark::Graphics
{

    // =========================================================================
    // Public Methods
    // =========================================================================

    bool AdaptiveProbeVolumes::Initialize(const APVSettings& settings)
    {
        if (!std::isfinite(settings.streamingDistance) || settings.streamingDistance <= 0.0f ||
            !std::isfinite(settings.subdivisionGeometryThreshold) || settings.subdivisionGeometryThreshold <= 0.0f ||
            !std::isfinite(settings.virtualOffsetDistance) || settings.virtualOffsetDistance < 0.0f ||
            !std::isfinite(settings.virtualOffsetSearchRadius) || settings.virtualOffsetSearchRadius <= 0.0f ||
            BrickLODSpacing(settings.defaultLOD) <= 0.0f)
        {
            return false;
        }
        Shutdown();
        m_settings = settings;
        m_bricks.clear();
        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "AdaptiveProbeVolumes initialized (streamingDist=%.1f, virtualOffsetDist=%.2f)",
                       settings.streamingDistance, settings.virtualOffsetDistance);
        return true;
    }

    void AdaptiveProbeVolumes::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "AdaptiveProbeVolumes shutting down (%zu bricks)",
                       m_bricks.size());
        m_bricks.clear();
        m_gpuBrickBuffer.reset();
        m_gpuConstantBuffer.reset();
        m_gpuOwner = nullptr;
        m_gpuBrickCount = 0;
        m_gpuBrickCapacity = 0;
        m_initialized = false;
    }

    bool AdaptiveProbeVolumes::CreateBrick(int32_t gridX, int32_t gridY, int32_t gridZ, BrickLOD lod)
    {
        if (!m_initialized || BrickLODSpacing(lod) <= 0.0f || m_bricks.size() >= 65536)
        {
            return false;
        }

        BrickID id{gridX, gridY, gridZ, lod};
        if (m_bricks.contains(id))
        {
            return false;
        }
        float spacing = BrickLODSpacing(lod);
        float brickSize = spacing * (APV_PROBES_PER_BRICK_AXIS - 1);

        APVBrick brick;
        brick.id = id;
        brick.spacing = spacing;
        brick.originX = gridX * brickSize;
        brick.originY = gridY * brickSize;
        brick.originZ = gridZ * brickSize;
        brick.loaded = true;

        m_bricks[id] = std::move(brick);
        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "APV brick created at (%d,%d,%d) LOD=%d spacing=%.2f", gridX,
                        gridY, gridZ, static_cast<int>(lod), spacing);
        return true;
    }

    bool AdaptiveProbeVolumes::SubdivideBrick(int32_t gridX, int32_t gridY, int32_t gridZ, BrickLOD parentLOD)
    {
        if (!m_initialized || parentLOD == BrickLOD::Fine || BrickLODSpacing(parentLOD) <= 0.0f ||
            gridX < INT32_MIN / 2 || gridX > (INT32_MAX - 1) / 2 || gridY < INT32_MIN / 2 ||
            gridY > (INT32_MAX - 1) / 2 || gridZ < INT32_MIN / 2 || gridZ > (INT32_MAX - 1) / 2 ||
            m_bricks.size() >= 65536)
        {
            return false;
        }

        BrickID parentID{gridX, gridY, gridZ, parentLOD};
        auto parentIt = m_bricks.find(parentID);
        if (parentIt == m_bricks.end())
        {
            return false;
        }
        // Preserve independently baked finer bricks. Preflight all octants before modifying the tree.
        const BrickLOD childLOD = static_cast<BrickLOD>(static_cast<int>(parentLOD) - 1);
        std::array<BrickID, 8> children{};
        size_t missing = 0;
        for (int i = 0; i < 8; ++i)
        {
            const BrickID id{gridX * 2 + (i & 1), gridY * 2 + ((i >> 1) & 1), gridZ * 2 + (i >> 2), childLOD};
            if (!m_bricks.contains(id))
            {
                children[missing++] = id;
            }
            else if (!parentIt->second.subdivided)
            {
                return false;
            }
        }
        if (!missing || m_bricks.size() + missing > 65536)
        {
            return false;
        }

        // References into an unordered_map survive insertion and rehash, unlike iterators.
        auto& parent = parentIt->second;
        const auto rollback = [&]
        {
            for (size_t i = 0; i < missing; ++i)
            {
                m_bricks.erase(children[i]);
            }
        };
        try
        {
            for (size_t i = 0; i < missing; ++i)
            {
                const auto& id = children[i];
                if (!CreateBrick(id.x, id.y, id.z, id.lod))
                {
                    rollback();
                    return false;
                }
                InterpolateBrickFromParent(m_bricks.at(id), parent);
            }
        }
        catch (const std::bad_alloc&)
        {
            rollback();
            return false;
        }
        parent.subdivided = true;
        return true;
    }

    void AdaptiveProbeVolumes::ApplyVirtualOffsets(const BrickID& id, const float* geometryDistances,
                                                   const float* geometryNormals)
    {
        if (!m_initialized)
        {
            return;
        }
        auto it = m_bricks.find(id);
        if (it == m_bricks.end())
        {
            return;
        }
        if (!geometryDistances || !geometryNormals)
        {
            return;
        }
        APVBrick& brick = it->second;

        for (int i = 0; i < APV_PROBES_PER_BRICK; ++i)
        {
            APVProbeData& probe = brick.probes[i];
            float dist = geometryDistances[i];

            if (!std::isfinite(dist) || !std::isfinite(geometryNormals[static_cast<size_t>(i) * 3]) ||
                !std::isfinite(geometryNormals[static_cast<size_t>(i) * 3 + 1]) ||
                !std::isfinite(geometryNormals[static_cast<size_t>(i) * 3 + 2]) || dist < 0.0f)
            {
                // Probe is inside geometry: mark invalid
                probe.valid = false;
                probe.offsetX = 0.0f;
                probe.offsetY = 0.0f;
                probe.offsetZ = 0.0f;
                continue;
            }

            // Every geometry pass replaces the previous displacement, including unobstructed probes.
            probe.offsetX = probe.offsetY = probe.offsetZ = 0.0f;
            if (dist < m_settings.virtualOffsetDistance)
            {
                float nx = geometryNormals[static_cast<size_t>(i) * 3 + 0];
                float ny = geometryNormals[static_cast<size_t>(i) * 3 + 1];
                float nz = geometryNormals[static_cast<size_t>(i) * 3 + 2];
                if (!ProbeMath::Normalize(nx, ny, nz))
                {
                    probe.valid = false;
                    continue;
                }
                float pushDist = m_settings.virtualOffsetDistance - dist + 0.05f;
                pushDist = std::min(pushDist, m_settings.virtualOffsetSearchRadius);

                probe.offsetX = nx * pushDist;
                probe.offsetY = ny * pushDist;
                probe.offsetZ = nz * pushDist;
            }

            probe.valid = true;
        }
    }

    void AdaptiveProbeVolumes::UpdateStreaming(float cameraPosX, float cameraPosY, float cameraPosZ)
    {
        if (!m_initialized)
        {
            return;
        }
        if (!std::isfinite(cameraPosX) || !std::isfinite(cameraPosY) || !std::isfinite(cameraPosZ))
        {
            return;
        }
        const double maxDistSq = static_cast<double>(m_settings.streamingDistance) * m_settings.streamingDistance;

        // Unload bricks that are too far from camera
        std::vector<BrickID> toUnload;
        for (auto& [id, brick] : m_bricks)
        {
            float halfExtent = brick.spacing * (APV_PROBES_PER_BRICK_AXIS - 1) * 0.5f;
            float cx = brick.originX + halfExtent;
            float cy = brick.originY + halfExtent;
            float cz = brick.originZ + halfExtent;

            double dx = static_cast<double>(cx) - cameraPosX;
            double dy = static_cast<double>(cy) - cameraPosY;
            double dz = static_cast<double>(cz) - cameraPosZ;
            double distSq = dx * dx + dy * dy + dz * dz;

            if (distSq > maxDistSq)
            {
                toUnload.push_back(id);
            }
        }

        // A nearby child can outlive its parent's streaming radius. Keep each corresponding
        // parent as both the fallback sample and the source for refilling missing octants.
        // Prune fine to coarse so that a whole branch can still leave in one update.
        const auto hasChildren = [this](const APVBrick& brick)
        {
            if (!brick.subdivided || brick.id.lod == BrickLOD::Fine)
            {
                return false;
            }
            // Only SubdivideBrick sets this flag, after checking the doubled coordinates.
            const BrickID& parent = brick.id;
            const auto childLOD = static_cast<BrickLOD>(static_cast<int>(parent.lod) - 1);
            for (int i = 0; i < 8; ++i)
            {
                if (m_bricks.contains(
                        {parent.x * 2 + (i & 1), parent.y * 2 + ((i >> 1) & 1), parent.z * 2 + (i >> 2), childLOD}))
                {
                    return true;
                }
            }
            return false;
        };
        const size_t before = m_bricks.size();
        for (int level = 0; level < static_cast<int>(BrickLOD::Count); ++level)
        {
            for (const BrickID& id : toUnload)
            {
                if (id.lod == static_cast<BrickLOD>(level))
                {
                    auto it = m_bricks.find(id);
                    if (it != m_bricks.end() && !hasChildren(it->second))
                    {
                        m_bricks.erase(it);
                    }
                }
            }
        }

        if (before != m_bricks.size())
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "APV streaming: unloaded %zu bricks, %zu remaining",
                            before - m_bricks.size(), m_bricks.size());
        }
    }

    void AdaptiveProbeVolumes::SetProbeData(const BrickID& id, int probeX, int probeY, int probeZ,
                                            const float shR[APV_SH_COEFFICIENTS], const float shG[APV_SH_COEFFICIENTS],
                                            const float shB[APV_SH_COEFFICIENTS])
    {
        auto it = m_bricks.find(id);
        if (it == m_bricks.end())
        {
            return;
        }
        if (!shR || !shG || !shB || probeX < 0 || probeX >= APV_PROBES_PER_BRICK_AXIS || probeY < 0 ||
            probeY >= APV_PROBES_PER_BRICK_AXIS || probeZ < 0 || probeZ >= APV_PROBES_PER_BRICK_AXIS)
        {
            return;
        }
        for (int i = 0; i < APV_SH_COEFFICIENTS; ++i)
        {
            if (!std::isfinite(shR[i]) || !std::isfinite(shG[i]) || !std::isfinite(shB[i]))
            {
                return;
            }
        }
        int localIdx = LocalProbeIndex(probeX, probeY, probeZ);
        APVProbeData& probe = it->second.probes[localIdx];

        for (int i = 0; i < APV_SH_COEFFICIENTS; ++i)
        {
            probe.r[i] = shR[i];
            probe.g[i] = shG[i];
            probe.b[i] = shB[i];
        }
    }

    APVIrradiance AdaptiveProbeVolumes::SampleIrradiance(float worldX, float worldY, float worldZ, float normalX,
                                                         float normalY, float normalZ) const
    {
        APVIrradiance result{};
        if (!m_initialized || !std::isfinite(worldX) || !std::isfinite(worldY) || !std::isfinite(worldZ) ||
            !std::isfinite(normalX) || !std::isfinite(normalY) || !std::isfinite(normalZ))
        {
            return result;
        }
        if (!ProbeMath::Normalize(normalX, normalY, normalZ))
        {
            return result;
        }

        // Search from finest to coarsest LOD
        for (int lodIdx = 0; lodIdx < static_cast<int>(BrickLOD::Count); ++lodIdx)
        {
            BrickLOD lod = static_cast<BrickLOD>(lodIdx);
            float spacing = BrickLODSpacing(lod);
            float brickSize = spacing * (APV_PROBES_PER_BRICK_AXIS - 1);

            const double gx = std::floor(static_cast<double>(worldX) / brickSize);
            const double gy = std::floor(static_cast<double>(worldY) / brickSize);
            const double gz = std::floor(static_cast<double>(worldZ) / brickSize);
            if (gx < INT32_MIN || gx > INT32_MAX || gy < INT32_MIN || gy > INT32_MAX || gz < INT32_MIN ||
                gz > INT32_MAX)
            {
                continue;
            }
            int32_t bx = static_cast<int32_t>(gx);
            int32_t by = static_cast<int32_t>(gy);
            int32_t bz = static_cast<int32_t>(gz);

            BrickID id{bx, by, bz, lod};
            auto it = m_bricks.find(id);
            // A streamed-out child leaves its loaded parent as the best available sample.
            if (it == m_bricks.end())
            {
                continue;
            }
            const APVBrick& brick = it->second;
            if (!brick.loaded || !std::isfinite(brick.spacing) || brick.spacing <= 0.0f)
            {
                continue;
            }

            // Local position within brick
            float localX = (worldX - brick.originX) / brick.spacing;
            float localY = (worldY - brick.originY) / brick.spacing;
            float localZ = (worldZ - brick.originZ) / brick.spacing;

            float maxIdx = static_cast<float>(APV_PROBES_PER_BRICK_AXIS - 1);
            localX = std::clamp(localX, 0.0f, maxIdx);
            localY = std::clamp(localY, 0.0f, maxIdx);
            localZ = std::clamp(localZ, 0.0f, maxIdx);

            int px0 = static_cast<int>(localX);
            int py0 = static_cast<int>(localY);
            int pz0 = static_cast<int>(localZ);
            int px1 = std::min(px0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);
            int py1 = std::min(py0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);
            int pz1 = std::min(pz0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);

            float fx = localX - px0;
            float fy = localY - py0;
            float fz = localZ - pz0;

            float weights[8] = {
                (1 - fx) * (1 - fy) * (1 - fz), fx * (1 - fy) * (1 - fz), (1 - fx) * fy * (1 - fz), fx * fy * (1 - fz),
                (1 - fx) * (1 - fy) * fz,       fx * (1 - fy) * fz,       (1 - fx) * fy * fz,       fx * fy * fz,
            };

            int localIndices[8] = {
                LocalProbeIndex(px0, py0, pz0), LocalProbeIndex(px1, py0, pz0), LocalProbeIndex(px0, py1, pz0),
                LocalProbeIndex(px1, py1, pz0), LocalProbeIndex(px0, py0, pz1), LocalProbeIndex(px1, py0, pz1),
                LocalProbeIndex(px0, py1, pz1), LocalProbeIndex(px1, py1, pz1),
            };

            // Evaluate SH basis for the surface normal
            float basis[APV_SH_COEFFICIENTS];
            EvaluateSHBasis(normalX, normalY, normalZ, basis);

            static constexpr float A0 = 3.14159265f;
            static constexpr float A1 = 2.09439510f;
            static constexpr float A2 = 0.78539816f;
            static constexpr float convWeights[APV_SH_COEFFICIENTS] = {A0, A1, A1, A1, A2, A2, A2, A2, A2};

            double totalWeight = 0.0, red = 0.0, green = 0.0, blue = 0.0;

            for (int corner = 0; corner < 8; ++corner)
            {
                const APVProbeData& probe = brick.probes[localIndices[corner]];
                if (!probe.valid)
                {
                    continue;
                }
                float w = weights[corner];
                totalWeight += w;

                double ir = 0.0, ig = 0.0, ib = 0.0;
                for (int c = 0; c < APV_SH_COEFFICIENTS; ++c)
                {
                    const double bw = static_cast<double>(basis[c]) * convWeights[c];
                    ir += probe.r[c] * bw;
                    ig += probe.g[c] * bw;
                    ib += probe.b[c] * bw;
                }

                red += std::max(0.0, ir) * w;
                green += std::max(0.0, ig) * w;
                blue += std::max(0.0, ib) * w;
            }

            // An invalid fine probe marks occluded geometry. Do not leak through to coarser probes.
            if (totalWeight <= 0.0)
            {
                return result;
            }
            return {ProbeMath::Narrow(red / totalWeight), ProbeMath::Narrow(green / totalWeight),
                    ProbeMath::Narrow(blue / totalWeight)};
        }

        return result;
    }

    // =========================================================================
    // Private Helpers
    // =========================================================================

    int AdaptiveProbeVolumes::LocalProbeIndex(int px, int py, int pz)
    {
        return pz * APV_PROBES_PER_BRICK_AXIS * APV_PROBES_PER_BRICK_AXIS + py * APV_PROBES_PER_BRICK_AXIS + px;
    }

    void AdaptiveProbeVolumes::EvaluateSHBasis(float nx, float ny, float nz, float outBasis[APV_SH_COEFFICIENTS])
    {
        outBasis[0] = 0.282095f;
        outBasis[1] = 0.488603f * ny;
        outBasis[2] = 0.488603f * nz;
        outBasis[3] = 0.488603f * nx;
        outBasis[4] = 1.092548f * nx * ny;
        outBasis[5] = 1.092548f * ny * nz;
        outBasis[6] = 0.315392f * (3.0f * nz * nz - 1.0f);
        outBasis[7] = 1.092548f * nx * nz;
        outBasis[8] = 0.546274f * (nx * nx - ny * ny);
    }

    void AdaptiveProbeVolumes::InterpolateBrickFromParent(APVBrick& child, const APVBrick& parent) const
    {
        for (int pz = 0; pz < APV_PROBES_PER_BRICK_AXIS; ++pz)
        {
            for (int py = 0; py < APV_PROBES_PER_BRICK_AXIS; ++py)
            {
                for (int px = 0; px < APV_PROBES_PER_BRICK_AXIS; ++px)
                {
                    int childIdx = LocalProbeIndex(px, py, pz);
                    APVProbeData& childProbe = child.probes[childIdx];

                    // Local octant coordinates avoid cancellation at large world origins.
                    constexpr int edge = APV_PROBES_PER_BRICK_AXIS - 1;
                    const float lx = 0.5f * ((child.id.x - parent.id.x * 2) * edge + px);
                    const float ly = 0.5f * ((child.id.y - parent.id.y * 2) * edge + py);
                    const float lz = 0.5f * ((child.id.z - parent.id.z * 2) * edge + pz);

                    int x0 = std::min(static_cast<int>(lx), APV_PROBES_PER_BRICK_AXIS - 1);
                    int y0 = std::min(static_cast<int>(ly), APV_PROBES_PER_BRICK_AXIS - 1);
                    int z0 = std::min(static_cast<int>(lz), APV_PROBES_PER_BRICK_AXIS - 1);
                    int x1 = std::min(x0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);
                    int y1 = std::min(y0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);
                    int z1 = std::min(z0 + 1, APV_PROBES_PER_BRICK_AXIS - 1);

                    float fx = lx - x0;
                    float fy = ly - y0;
                    float fz = lz - z0;

                    // Trilinear interpolation of parent SH data
                    float w[8] = {
                        (1 - fx) * (1 - fy) * (1 - fz),
                        fx * (1 - fy) * (1 - fz),
                        (1 - fx) * fy * (1 - fz),
                        fx * fy * (1 - fz),
                        (1 - fx) * (1 - fy) * fz,
                        fx * (1 - fy) * fz,
                        (1 - fx) * fy * fz,
                        fx * fy * fz,
                    };

                    int pi[8] = {
                        LocalProbeIndex(x0, y0, z0), LocalProbeIndex(x1, y0, z0), LocalProbeIndex(x0, y1, z0),
                        LocalProbeIndex(x1, y1, z0), LocalProbeIndex(x0, y0, z1), LocalProbeIndex(x1, y0, z1),
                        LocalProbeIndex(x0, y1, z1), LocalProbeIndex(x1, y1, z1),
                    };

                    childProbe.r.fill(0.0f);
                    childProbe.g.fill(0.0f);
                    childProbe.b.fill(0.0f);

                    float validWeight = 0.0f;
                    for (int corner = 0; corner < 8; ++corner)
                    {
                        if (parent.probes[pi[corner]].valid)
                        {
                            validWeight += w[corner];
                        }
                    }
                    childProbe.valid = validWeight > 0.0f;
                    if (!childProbe.valid)
                    {
                        continue;
                    }
                    for (int c = 0; c < APV_SH_COEFFICIENTS; ++c)
                    {
                        double r = 0.0, g = 0.0, b = 0.0;
                        for (int corner = 0; corner < 8; ++corner)
                        {
                            const auto& probe = parent.probes[pi[corner]];
                            if (!probe.valid)
                            {
                                continue;
                            }
                            const double weight = w[corner];
                            r += probe.r[c] * weight;
                            g += probe.g[c] * weight;
                            b += probe.b[c] * weight;
                        }
                        childProbe.r[c] = ProbeMath::Narrow(r / validWeight);
                        childProbe.g[c] = ProbeMath::Narrow(g / validWeight);
                        childProbe.b[c] = ProbeMath::Narrow(b / validWeight);
                    }
                }
            }
        }
    }

    // =========================================================================
    // GPU Resource Management
    // =========================================================================

    namespace
    {
        struct alignas(16) APVConfigCB
        {
            float streamingDistance;
            float subdivisionThreshold;
            float virtualOffsetDistance;
            uint32_t activeBrickCount;
        };

        APVConfigCB MakeAPVConfig(const APVSettings& settings, uint32_t count)
        {
            return {settings.streamingDistance, settings.subdivisionGeometryThreshold, settings.virtualOffsetDistance,
                    count};
        }

        constexpr uint32_t kFloatsPerProbe = APV_SH_COEFFICIENTS * 3 + 4;
        constexpr uint32_t kFloatsPerBrick = APV_PROBES_PER_BRICK * kFloatsPerProbe;
    } // namespace
    bool AdaptiveProbeVolumes::CreateGPUResources(Spark::RHI::IRHIDevice* device)
    {
        if (!device)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "AdaptiveProbeVolumes::CreateGPUResources: null device");
            return false;
        }

        if (!m_initialized)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "AdaptiveProbeVolumes::CreateGPUResources: system not initialized");
            return false;
        }

        // Create structured buffer for brick probe data
        // Each brick has 64 probes, each with 27 SH floats + 3 offset floats + 1 validity float = 31 floats
        // Use a generous initial capacity for streaming
        static constexpr uint32_t kInitialBrickCapacity = 256;
        uint64_t bufferSize = static_cast<uint64_t>(kInitialBrickCapacity) * kFloatsPerBrick * sizeof(float);

        Spark::RHI::RHIBufferDesc brickDesc;
        brickDesc.size = bufferSize;
        // Address a brick as 64 contiguous probe elements. A whole brick exceeds D3D11's stride limit.
        brickDesc.stride = kFloatsPerProbe * sizeof(float);
        brickDesc.usage = Spark::RHI::RHIBufferUsage::Structured;
        brickDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        brickDesc.initialData = nullptr;
        brickDesc.debugName = "APV_BrickBuffer";

        auto brickBuffer = device->CreateBuffer(brickDesc);
        if (!brickBuffer)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "AdaptiveProbeVolumes::CreateGPUResources: failed to create brick buffer");
            return false;
        }

        const auto cbData = MakeAPVConfig(m_settings, 0);

        Spark::RHI::RHIBufferDesc cbDesc;
        cbDesc.size = sizeof(APVConfigCB);
        cbDesc.stride = 0;
        cbDesc.usage = Spark::RHI::RHIBufferUsage::Constant;
        cbDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        cbDesc.initialData = &cbData;
        cbDesc.debugName = "APV_ConfigCB";

        auto constantBuffer = device->CreateBuffer(cbDesc);
        if (!constantBuffer)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "AdaptiveProbeVolumes::CreateGPUResources: failed to create constant buffer");
            return false;
        }

        m_gpuOwner = device;
        m_gpuBrickBuffer = std::move(brickBuffer);
        m_gpuConstantBuffer = std::move(constantBuffer);
        m_gpuBrickCount = 0;
        m_gpuBrickCapacity = kInitialBrickCapacity;

        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "AdaptiveProbeVolumes: GPU resources created (brick buffer capacity=%u, config CB)",
                       kInitialBrickCapacity);
        return true;
    }

    void AdaptiveProbeVolumes::UploadBrickDataToGPU(Spark::RHI::IRHIDevice* device)
    {
        if (!device || device != m_gpuOwner || !m_gpuBrickBuffer || !m_gpuConstantBuffer || !m_initialized)
        {
            return;
        }

        const auto brickCount = static_cast<uint32_t>(m_bricks.size());
        const auto config = MakeAPVConfig(m_settings, brickCount);
        if (brickCount == 0)
        {
            device->UpdateBuffer(m_gpuConstantBuffer.get(), &config, sizeof(config));
            m_gpuBrickCount = 0;
            return;
        }

        std::unique_ptr<Spark::RHI::IRHIBuffer> replacement;
        if (brickCount > m_gpuBrickCapacity)
        {
            Spark::RHI::RHIBufferDesc desc;
            desc.size = static_cast<uint64_t>(brickCount) * kFloatsPerBrick * sizeof(float);
            desc.stride = kFloatsPerProbe * sizeof(float);
            desc.usage = Spark::RHI::RHIBufferUsage::Structured;
            desc.access = Spark::RHI::RHIBufferAccess::Dynamic;
            desc.debugName = "APV_BrickData";
            replacement = device->CreateBuffer(desc);
            if (!replacement)
            {
                return;
            }
        }
        std::vector<float> packedData(static_cast<size_t>(brickCount) * kFloatsPerBrick);

        uint32_t brickIdx = 0;
        for (const auto& [id, brick] : m_bricks)
        {
            float* brickBase = &packedData[static_cast<size_t>(brickIdx) * kFloatsPerBrick];

            for (int p = 0; p < APV_PROBES_PER_BRICK; ++p)
            {
                const APVProbeData& probe = brick.probes[p];
                float* dst = &brickBase[static_cast<size_t>(p) * kFloatsPerProbe];

                for (int c = 0; c < APV_SH_COEFFICIENTS; ++c)
                {
                    dst[c] = probe.r[c];
                }
                for (int c = 0; c < APV_SH_COEFFICIENTS; ++c)
                {
                    dst[APV_SH_COEFFICIENTS + c] = probe.g[c];
                }
                for (int c = 0; c < APV_SH_COEFFICIENTS; ++c)
                {
                    dst[2 * APV_SH_COEFFICIENTS + c] = probe.b[c];
                }
                dst[27] = probe.offsetX;
                dst[28] = probe.offsetY;
                dst[29] = probe.offsetZ;
                dst[30] = probe.valid ? 1.0f : 0.0f;
            }

            ++brickIdx;
        }

        auto* target = replacement ? replacement.get() : m_gpuBrickBuffer.get();
        device->UpdateBuffer(target, packedData.data(), packedData.size() * sizeof(float));
        if (replacement)
        {
            m_gpuBrickBuffer = std::move(replacement);
            m_gpuBrickCapacity = brickCount;
        }
        device->UpdateBuffer(m_gpuConstantBuffer.get(), &config, sizeof(config));
        m_gpuBrickCount = brickCount;

        SPARK_LOG_TRACE(Spark::LogCategory::Graphics, "AdaptiveProbeVolumes: uploaded %u bricks to GPU", brickCount);
    }

} // namespace Spark::Graphics
