/**
 * @file ProbeInterpolate.hlsl
 * @brief Trilinear interpolation of irradiance probe grid for indirect lighting
 *
 * CS 5.0 compatible. For each pixel, finds the 8 surrounding probes in the
 * grid and trilinearly interpolates their SH coefficients, then evaluates
 * the SH to produce an irradiance value in the surface normal direction.
 *
 * Dispatch: ceil(width/8) x ceil(height/8) x 1
 */

// ============================================================================
// Resources
// ============================================================================

struct ProbeData
{
    float3 position;
    float padding;
    float4 shCoeffs[3]; // RGB channels, 4 SH coefficients each (L0 + L1)
};

StructuredBuffer<ProbeData> g_Probes : register(t0);
Texture2D<float4> g_GBufferNormals : register(t1);
Texture2D<float> g_GBufferDepth : register(t2);

RWTexture2D<float4> g_OutputGI : register(u0);

cbuffer ProbeInterpolateConstants : register(b0)
{
    float4x4 InvViewProj;
    float3 GridOrigin;     ///< World-space origin of probe grid
    float GridSpacing;     ///< Distance between probes
    int3 GridDimensions;   ///< Number of probes in X, Y, Z
    float GIIntensity;
    float ScreenWidth;
    float ScreenHeight;
    float2 _Pad;
};

// ============================================================================
// SH Evaluation
// ============================================================================

static const float SH_C0 = 0.282095;
static const float SH_C1 = 0.488603;

float3 EvaluateSH(float4 shR, float4 shG, float4 shB, float3 normal)
{
    float4 sh = float4(SH_C0, SH_C1 * normal.y, SH_C1 * normal.z, SH_C1 * normal.x);
    return float3(dot(shR, sh), dot(shG, sh), dot(shB, sh));
}

// ============================================================================
// Grid Lookup
// ============================================================================

uint ProbeIndex(uint3 gridPos)
{
    uint3 dimensions = uint3(GridDimensions);
    gridPos = min(gridPos, dimensions - 1);
    return gridPos.x + gridPos.y * dimensions.x + gridPos.z * dimensions.x * dimensions.y;
}

// ============================================================================
// Main Kernel
// ============================================================================

[numthreads(8, 8, 1)]
void CSInterpolateProbes(uint3 dtid : SV_DispatchThreadID)
{
    uint outputWidth, outputHeight;
    g_OutputGI.GetDimensions(outputWidth, outputHeight);
    // The last workgroup can extend past the active viewport inside a larger pooled target.
    if (dtid.x >= outputWidth || dtid.y >= outputHeight ||
        dtid.x >= ScreenWidth || dtid.y >= ScreenHeight)
    {
        return;
    }

    // Reject invalid grids before dividing or forming an index. Division checks
    // bound the grid product without overflowing even for corrupt dimensions.
    uint probeCount, probeStride;
    g_Probes.GetDimensions(probeCount, probeStride);
    uint normalWidth, normalHeight, depthWidth, depthHeight;
    g_GBufferNormals.GetDimensions(normalWidth, normalHeight);
    g_GBufferDepth.GetDimensions(depthWidth, depthHeight);
    if (!isfinite(ScreenWidth) || !isfinite(ScreenHeight) || ScreenWidth <= 0.0 || ScreenHeight <= 0.0 ||
        dtid.x >= normalWidth || dtid.y >= normalHeight || dtid.x >= depthWidth || dtid.y >= depthHeight ||
        !isfinite(GridSpacing) || GridSpacing <= 0.0 || any(GridDimensions <= 0) ||
        !all(isfinite(GridOrigin)) || !isfinite(GIIntensity))
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    uint3 dimensions = uint3(GridDimensions);
    if (dimensions.x > probeCount || dimensions.y > probeCount / dimensions.x)
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    uint planeSize = dimensions.x * dimensions.y;
    if (dimensions.z > probeCount / planeSize)
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }

    float depth = g_GBufferDepth[dtid.xy];
    if (!isfinite(depth) || depth >= 1.0)
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }

    float2 uv = (dtid.xy + 0.5) / float2(ScreenWidth, ScreenHeight);
    float4 clipPos = float4(uv * 2.0 - 1.0, depth, 1.0);
    clipPos.y = -clipPos.y;
    float4 worldPos4 = mul(clipPos, InvViewProj);
    if (!all(isfinite(worldPos4)) || worldPos4.w == 0.0)
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    float3 worldPos = worldPos4.xyz / worldPos4.w;

    float3 normal = g_GBufferNormals[dtid.xy].xyz * 2.0 - 1.0;
    float normalLengthSquared = dot(normal, normal);
    if (!isfinite(normalLengthSquared) || normalLengthSquared <= 0.0)
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    normal = normalize(normal);

    // Find grid cell containing this world position
    float3 gridCoord = (worldPos - GridOrigin) / GridSpacing;
    if (!all(isfinite(gridCoord)))
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    // Clamp before integer conversion. Distant geometry can otherwise exceed
    // the integer range even though the final probe index would be clamped.
    gridCoord = clamp(gridCoord, 0.0, float3(dimensions - 1));
    uint3 baseCell = min(uint3(floor(gridCoord)), dimensions - 1);
    float3 frac3 = gridCoord - float3(baseCell);

    // Trilinear interpolation of 8 surrounding probes
    float3 irradiance = float3(0, 0, 0);
    for (int dz = 0; dz < 2; dz++)
    {
        for (int dy = 0; dy < 2; dy++)
        {
            for (int dx = 0; dx < 2; dx++)
            {
                uint3 cell = baseCell + uint3(dx, dy, dz);
                uint idx = ProbeIndex(cell);
                ProbeData probe = g_Probes[idx];

                float3 shIrradiance = EvaluateSH(probe.shCoeffs[0], probe.shCoeffs[1],
                                                  probe.shCoeffs[2], normal);

                float wx = dx == 0 ? (1.0 - frac3.x) : frac3.x;
                float wy = dy == 0 ? (1.0 - frac3.y) : frac3.y;
                float wz = dz == 0 ? (1.0 - frac3.z) : frac3.z;
                float weight = wx * wy * wz;

                irradiance += shIrradiance * weight;
            }
        }
    }

    float3 outputIrradiance = irradiance * GIIntensity;
    if (!all(isfinite(outputIrradiance)))
    {
        g_OutputGI[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }
    g_OutputGI[dtid.xy] = float4(max(outputIrradiance, float3(0, 0, 0)), 1.0);
}
