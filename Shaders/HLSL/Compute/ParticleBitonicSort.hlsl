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

[numthreads(256, 1, 1)]
void BitonicSortCS(uint3 dispatchId : SV_DispatchThreadID)
{
    uint index = dispatchId.x;
    // Generate keys once per view before running the compare stages.
    if (level == 0)
    {
        if (index < min(elementCount, indirectArgs[1]))
        {
            float3 position = particles[aliveList[index]].positionAge.xyz;
            sortKeys[index] = -dot(float4(position, 1.0), viewDepth);
        }
        else if (index < elementCount)
        {
            sortKeys[index] = 3.402823466e+38;
            aliveList[index] = 0;
        }
        return;
    }
    uint partner = index ^ descendMask;
    if (index >= elementCount || partner <= index || partner >= elementCount)
    {
        return;
    }
    float keyA = sortKeys[index];
    float keyB = sortKeys[partner];
    uint valueA = aliveList[index];
    uint valueB = aliveList[partner];
    bool ascending = (index & level) == 0;
    bool exchange = ascending ? keyA > keyB : keyA < keyB;
    sortKeys[index] = exchange ? keyB : keyA;
    sortKeys[partner] = exchange ? keyA : keyB;
    aliveList[index] = exchange ? valueB : valueA;
    aliveList[partner] = exchange ? valueA : valueB;
}
