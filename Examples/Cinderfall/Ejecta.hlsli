#ifndef CINDERFALL_EJECTA_HLSLI
#define CINDERFALL_EJECTA_HLSLI

// Stable world-space jet identities, including across the DXBC and DXIL paths.
float4 ejectaSeed(uint id)
{
    uint4 bits = id * 4u + uint4(1, 2, 3, 4);
    bits ^= bits >> 16u;
    bits *= 0x7feb352du;
    bits ^= bits >> 15u;
    bits *= 0x846ca68bu;
    bits ^= bits >> 16u;
    return float4(bits & 0x00ffffffu) / 16777216.0;
}

// Stretch the fine spray along its velocity. The larger globs stay cohesive,
// with the same slowly tumbling texture shaping the silhouette and crust.
void drawMelt(float3 ro, float3 rd, float3 pos, float3 velocity, float radius, float heat,
              float seed, inout float depth, inout float3 color)
{
    float3 rel = pos - ro;
    float mass = smoothstep(0.055, 0.14, radius);
    float3 tail = -velocity * (0.004 + 0.011 * seed) * (1.0 - 0.62 * mass);
    float3 axis = tail - rd * dot(tail, rd);
    float3 offset = rel - rd * dot(rel, rd);
    float u = saturate(-dot(axis, offset) / max(0.000001, dot(axis, axis)));
    float3 miss = offset + axis * u;
    float d = dot(rel + tail * u, rd);
    float r = radius * (1.0 - (0.67 - 0.44 * mass) * u * u);
    float footprint = max(0.0001, d / shot.z);
    float width = max(r, 0.54 * footprint);
    float r2 = dot(miss, miss);
    float bound = width * (1.0 + 0.32 * mass) + footprint;
    if (d < 0.35 || d - bound > depth || r2 > bound * bound)
        return;

    float3 pattern = -miss / width;
    float3 key = float3(seed * 61.0, u * (2.6 - 2.2 * mass), seed * 17.0);
    if (mass > 0.0)
    {
        pattern.xy = rot(pattern.xy, seed * TAU + cfAge(shot.x) * (1.7 + seed * 3.2));
        float lobes = noise3(pattern * 1.48 + key);
        width *= 1.0 + mass * 0.64 * (lobes - 0.5);
    }
    float cap = sqrt(max(0.0, width * width - r2));
    float front = d - cap;
    if (front >= depth)
        return;

    float coverage = saturate(0.5 + (width - sqrt(r2)) / footprint) * saturate(r / (0.54 * footprint));
    float3 n = -(miss + rd * cap) / width;
    float3 surface = lerp(n, pattern - rd * cap / width, mass);
    float crust = noise3(surface * (2.8 - 1.32 * mass) + key);
    float seam = 1.0 - smoothstep(0.016, 0.066, abs(crust - 0.46));
    float molten = smoothstep(0.58, 0.84, crust + heat * 0.34 + 0.1 * cap / width - 0.31 * mass);
    float3 basalt = float3(0.042, 0.026, 0.032) * (0.9 + n.y * 0.6);
    float3 fire = lerp(float3(2.1, 0.098, 0.007), float3(8.0, 1.86, 0.21), heat * heat);
    float emission = lerp(0.13, 0.007, mass) + molten + seam * (0.42 + 1.24 * mass);
    float3 glow = fire * heat * emission * (1.0 - 0.53 * u);
    color = lerp(color, basalt + glow, coverage * exp2(-(0.018 - 0.012 * mass) * d));
    if (coverage > 0.5)
        depth = front;
}

// A drop breaks apart on contact. The crown carries some outward momentum
// and each secondary parabola ends on the terrain beneath its own endpoint.
void meltSplash(float3 ro, float3 rd, float t, float age, float3 contact, float2 drift,
                float radius, float seed, inout float depth, inout float3 color)
{
    [loop]
    for (int k = 0; k < 3; ++k)
    {
        float life = 0.24 + 0.27 * frac(seed * 8.1 + k * 0.41);
        if (age >= life)
            continue;
        float2 v = 0.72 * drift + rot(float2(0.87 + 0.52 * seed, 0.0), TAU * (seed + k / 3.0));
        float y = basaltHeight(contact.xz + v * life, t + life - age);
        float vy = 4.905 * life + (y - contact.y) / life;
        float3 p = contact + float3(v.x, vy - 4.905 * age, v.y) * age;
        float3 velocity = float3(v.x, vy - 9.81 * age, v.y);
        drawMelt(ro, rd, p, velocity, radius * (0.58 - 0.32 * age / life),
                 0.91 - 0.54 * age / life, seed, depth, color);
    }
}

float3 moltenEjecta(float3 ro, float3 rd, inout float depth, float t, float3 color)
{
    float age = cfAge(t);
    // The crane looks down +Z throughout the eruption.
    if (age < 6.6 / 24.0 || age > 5.7 || rd.z < 0.001)
        return color;

    // Invert each expanding cross-section of the river at the ray's Z.
    // Test the two bracketing jets in flight. Near the crest and landing
    // surface, include neighbors for bulky globs and lateral splashback.
    [loop]
    for (int i = 0; i < 30; ++i)
    {
        float4 row = ejectaSeed(uint(i));
        float z = 10.8 - (i + row.x) * 0.61;
        float range = basaltRange(float2(0.0, z));
        float crest = (range + 1.6) / 24.0;
        if (age < crest || age > crest + 5.1)
            continue;

        // Undo groundShade's inward material-space drift on the crest.
        float scale = 1.0 - (0.44 + 1.78 * smoothstep(0.0, 2.6, 1.6) * exp2(-0.044 * 1.6)) / range;
        float center = basaltRiverCenter(z * scale) / scale;
        float elapsed = age - (basaltRange(float2(center, z)) + 1.6) / 24.0;
        float vz = (1.9 + 2.7 * row.y) * z / range * saturate((8.0 + z) * 0.14);
        float along = (z + vz * elapsed - ro.z) / rd.z;
        if (along < 0.0 || along > depth + (elapsed > 1.46 ? 2.2 : 0.85))
            continue;
        float2 ray = ro.xy + along * rd.xy;
        float drift = center * 3.8 / range + 0.91 * (row.z - 0.5);
        float spread = 0.93 + 1.67 * row.w;
        bool heavy = (uint(i) % 3u) == 1u;
        float pitch = heavy ? 0.4 : 0.14;
        float cell = (ray.x - center - drift * elapsed) / (pitch * (1.0 + spread * elapsed));
        int count = heavy ? 3 : 9;
        int margin = heavy && elapsed < 0.42 ? 1 : 0;
        if (elapsed > 1.46 && ray.y < 2.5)
            margin = heavy ? 1 : 2;
        if (abs(cell) > count + 1.0 + margin || ray.y < -3.65)
            continue;

        [loop]
        for (int lane = -margin; lane < 2 + margin; ++lane)
        {
            int index = int(floor(cell)) + lane;
            if (abs(index) > count)
                continue;
            float4 seed = ejectaSeed(uint(64 + i * 32 + index));
            float x = pitch * (index + 0.45 * (seed.x - 0.5));
            float2 source = float2(center + x, z);
            float flight = age - (basaltRange(source) + 1.6) / 24.0;
            float life = 1.52 + seed.y * (3.01 - 0.11 * abs(z));
            float after = flight - life;
            if (flight < 0.0 || after > 0.51)
                continue;
            float2 velocity = float2(drift + spread * x, vz);
            float radius = heavy ? 0.056 + 0.19 * seed.z * seed.z : 0.012 + 0.033 * seed.z;
            float h = 1.16 + 4.905 * flight * (life - flight);
            // Bound the unknown landing height by the deepest trench and
            // highest rim. Reject misses before sampling the crater field.
            if (after < 0.0 && (ray.y > h + 1.4 || ray.y < h - 3.55 * flight / life - 1.4))
                continue;
            if (after >= 0.0 && ray.y > 2.5)
                continue;

            float2 endXZ = source + velocity * life;
            float endY = basaltHeight(endXZ, t - after);
            if (after >= 0.0)
            {
                meltSplash(ro, rd, t, after, float3(endXZ.x, endY, endXZ.y), velocity,
                           radius, seed.w, depth, color);
                continue;
            }

            // Solve for launch speed using the crest and actual landing
            // height, so cooling drops meet the new bowl without hovering.
            float vy = 4.905 * life + (endY - 1.16) / life;
            float2 q = source + velocity * flight;
            float3 p = float3(q.x, 1.16 + flight * (vy - 4.905 * flight), q.y);
            float3 v = float3(velocity.x, vy - 9.81 * flight, velocity.y);
            float heat = saturate(1.08 - (0.46 + 0.26 * seed.w) * flight / life);
            drawMelt(ro, rd, p, v, radius, heat, seed.w, depth, color);
        }
    }
    return color;
}
#endif
