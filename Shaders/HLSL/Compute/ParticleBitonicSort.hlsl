/** Global bitonic sort. Dispatch one pass per (level, descendMask). */
cbuffer SortConstants : register(b0)
{
    uint level;
    uint descendMask;
    uint elementCount;
    uint pad0;
    float4 viewDepth;
};

// Same 64-byte layout as GPUParticleData. Only the position is used here.
struct Particle
{
    float4 positionAge;
    float4 velocityLifetime;
    float4 color;
    float4 sizeRotationAndFlags;
};
StructuredBuffer<Particle> particles : register(t0);
RWStructuredBuffer<float> sortKeys : register(u0);
RWStructuredBuffer<uint> aliveList : register(u1);
RWBuffer<uint> indirectArgs : register(u2);

void GenerateKey(uint index)
{
    if (index >= elementCount)
        return;
    if (index < min(elementCount, indirectArgs[1]))
    {
        float3 position = particles[aliveList[index]].positionAge.xyz;
        sortKeys[index] = -dot(float4(position, 1.0), viewDepth);
    }
    else
    {
        sortKeys[index] = 3.402823466e+38;
        aliveList[index] = 0;
    }
}

void SortPair(uint pairIndex)
{
    if (level == 0)
    {
        // One 512-thread group generates all 1024 keys.
        GenerateKey(pairIndex * 2);
        GenerateKey(pairIndex * 2 + 1);
        return;
    }
    if (descendMask == 0 || pairIndex >= elementCount / 2)
        return;
    // Insert a zero bit at descendMask. Every thread owns a unique pair,
    // including pairs in the upper half of a 1024-element block.
    uint low = ((pairIndex & ~(descendMask - 1)) << 1) | (pairIndex & (descendMask - 1));
    uint high = low | descendMask;
    if (high >= elementCount)
        return;
    float keyA = sortKeys[low];
    float keyB = sortKeys[high];
    uint valueA = aliveList[low];
    uint valueB = aliveList[high];
    bool ascending = (low & level) == 0;
    bool exchange = ascending ? keyA > keyB : keyA < keyB;
    sortKeys[low] = exchange ? keyB : keyA;
    sortKeys[high] = exchange ? keyA : keyB;
    aliveList[low] = exchange ? valueB : valueA;
    aliveList[high] = exchange ? valueA : valueB;
}

[numthreads(512, 1, 1)]
void CSBitonicSort(uint3 dispatchId : SV_DispatchThreadID)
{
    SortPair(dispatchId.x);
}

[numthreads(512, 1, 1)]
void CSBitonicMerge(uint3 dispatchId : SV_DispatchThreadID)
{
    SortPair(dispatchId.x);
}

// Preserve the previous offline shader entry point.
[numthreads(512, 1, 1)]
void BitonicSortCS(uint3 dispatchId : SV_DispatchThreadID)
{
    SortPair(dispatchId.x);
}
