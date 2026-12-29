/**
 * @file HiZBuild.hlsl
 * @brief GPU compute shader for hierarchical Z-buffer mip generation
 *
 * Downsamples the depth buffer into a mip chain where each texel stores
 * the maximum depth of the 2x2 block from the previous level. Used by
 * GPUCull.hlsl for occlusion queries.
 *
 * Dispatch per mip: ceil(mipWidth / 8), ceil(mipHeight / 8), 1
 */

cbuffer HiZConstants : register(b0)
{
    uint2 SrcMipDimensions;
    float2 TexelSize; // Reciprocal source size. Integer loads avoid sampling across mip boundaries.
};

Texture2D<float>   inputMip : register(t0);
RWTexture2D<float> outputMip : register(u0);

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 texel = dispatchThreadId.xy;
    uint2 outputSize;
    outputMip.GetDimensions(outputSize.x, outputSize.y);

    if (texel.x >= outputSize.x || texel.y >= outputSize.y)
        return;

    // Mip zero copies depth without filtering.
    if (all(SrcMipDimensions == outputSize))
    {
        outputMip[texel] = inputMip[texel];
        return;
    }

    // Include the final source row/column when an odd dimension halves.
    uint2 srcBegin = texel * SrcMipDimensions / outputSize;
    uint2 srcEnd = (texel + 1) * SrcMipDimensions / outputSize;
    float maxDepth = 0.0;
    for (uint y = srcBegin.y; y < srcEnd.y; ++y)
    {
        for (uint x = srcBegin.x; x < srcEnd.x; ++x)
        {
            maxDepth = max(maxDepth, inputMip[uint2(x, y)]);
        }
    }
    outputMip[texel] = maxDepth;
}
