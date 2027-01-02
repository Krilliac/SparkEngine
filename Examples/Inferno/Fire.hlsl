// One immutable slice per simulation time. The direct queue inserts a UAV
// barrier before each dispatch so every neighbour comes from the same tick.
RWStructuredBuffer<float4> History : register(u0);
cbuffer FireParams : register(b0)
{
    uint Tick, Side, Hertz;
    int Wind;
    float AddedMoisture, FuelScale;
    uint Lightning, Rain;
};

float4 Previous(int2 p, uint baseIndex)
{
    if (any(p < 0) || any(p >= int(Side)))
        return 0;
    return History[baseIndex + uint(p.y) * Side + uint(p.x)];
}

[numthreads(8, 8, 1)]
void FireCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= Side))
        return;

    uint slice = Side * Side;
    uint index = Tick * slice + id.y * Side + id.x;
    int2 cell = int2(id.xy);
    float2 world = float2(cell) + 0.5 - 0.5 * Side;
    float dt = 1.0 / Hertz;
    float seconds = Tick * dt;

    // Patchy duff and slowly varying damp pockets break up straight edges.
    float patch = sin(dot(world, float2(0.37, -0.61))) * cos(world.y * 0.33);
    float litter = frac(52.982 * frac(dot(world, float2(0.06711, 0.00584))));
    float fuel = FuelScale * (0.91 + 0.17 * litter + 0.16 * patch);
    if (Tick == 0)
    {
        float initial = 0.085 + 0.045 * sin(0.26 * world.x + 0.51 * world.y) - 0.024 * patch;
        History[index] = float4(0, 0, 0, saturate(initial + AddedMoisture));
        return;
    }

    uint prev = (Tick - 1) * slice;
    float4 old = Previous(cell, prev);
    float rainRate = Rain * smoothstep(34.0, 37.0, seconds);
    float wet = saturate(old.w + dt * (0.18 * rainRate - 0.027 * old.x));
    float burned = old.y;
    float heat = old.x;

    // Heat below ignition stores accumulated exposure. Only burning cells
    // radiate. A diagonal step crosses sqrt(2) metres and is correspondingly
    // slower. The strongest source drives spread so dense fronts do not
    // accelerate merely because more cells touch the advancing edge.
    const float ignition = 0.22;
    if (burned == 0 && heat < ignition)
    {
        float exposure = 0;
        [unroll] for (int j = -1; j <= 1; ++j)
        {
            [unroll] for (int i = -1; i <= 1; ++i)
            {
                if (i == 0 && j == 0)
                    continue;
                float source = Previous(cell - int2(i, j), prev).x;
                float speed = i == 0 ? 0.90 : i == Wind ? 1.75 : 0.39;
                if (i != 0 && j != 0)
                    speed = i == Wind ? 0.82 : 0.34;
                exposure = max(exposure, speed * smoothstep(0.35, 0.90, source));
            }
        }
        float dryness = saturate(1.13 - 1.6 * wet);
        heat += dt * (ignition * exposure * fuel * dryness - 0.012 * heat - 0.25 * rainRate);
        if (heat >= ignition)
            heat = 1.0;
    }

    float2 toStrike = world - float2(-10, 0);
    if (Lightning && Tick == 5 * Hertz && dot(toStrike, toStrike) <= 2.5)
        heat = 1.0;

    // Cumulative consumption survives cooling. Rain soaks the bed, reducing
    // combustion and emissions before the smoke already aloft disperses.
    if (heat >= ignition && burned < 1)
    {
        float flame = (1 - smoothstep(0.76, 1.0, burned)) * (1 - smoothstep(0.18, 0.68, wet));
        heat = lerp(heat, flame, 5 * dt);
        burned = saturate(burned + dt * heat / (11.5 * fuel));
    }
    else if (burned > 0)
        heat *= 1 - 1.85 * dt;

    // Upwind transport (3.2 m/s) with transverse diffusion and open edges.
    float smoke = old.z + 3.2 * dt * (Previous(cell - int2(Wind, 0), prev).z - old.z);
    smoke += 0.48 * dt * (Previous(cell + int2(0, 1), prev).z + Previous(cell - int2(0, 1), prev).z - 2 * old.z);
    smoke += dt * (0.53 * max(0, heat - ignition) - (0.17 + 0.24 * rainRate) * smoke);
    History[index] = saturate(float4(heat, burned, smoke, wet));
}
