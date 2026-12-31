// Cinderfall | The solar reliquary
// Material 10 is the eclipse, 11..13 are the graduated armillae,
// 14 is chased wire, 15 is the garnet set in each lancet.
#ifndef CINDERFALL_RELIC_HLSLI
#define CINDERFALL_RELIC_HLSLI

// Local XY is the plane of each dial. Precession and axial rotation have
// separate periods. Each pose returns to its initial state after 24 seconds.
float3 relicDial(float3 p, float a, float id)
{
    if (id == 11.0)
    {
        p.xy = rot(p.xy, 0.32 + 0.25 * cos(a));
        p.yz = rot(p.yz, 0.41 * sin(a + 0.4));
        p.xy = rot(p.xy, -a);
    }
    else if (id == 12.0)
    {
        p.xy = rot(p.xy, 0.55 + a);
        p.xz = rot(p.xz, 1.07 + 0.41 * sin(2.0 * a));
        p.xy = rot(p.xy, 2.0 * a);
    }
    else
    {
        p.xy = rot(p.xy, 1.2 - a);
        p.yz = rot(p.yz, 0.94 + 0.39 * cos(a));
        p.xy = rot(p.xy, -2.0 * a);
    }
    return p;
}

float2 relicNear(float2 hit, float d, float id)
{
    return d < hit.x ? float2(d, id) : hit;
}

float2 relicRing(float2 hit, float3 q, float radius, float id)
{
    float2 uv = float2(length(q.xy) - radius, q.z);
    float bound = length(uv) - (id == 11.0 ? 0.54 : 0.20);
    if (bound > 0.12)
        return relicNear(hit, bound, id);

    // A broad, chamfered enamel track flanked by twin gilded rails.
    float2 b = abs(uv);
    float facet = (b.x + b.y - 0.119) * 0.70710678;
    float track = max(facet, max(b.x - 0.084, b.y - 0.061));
    hit = relicNear(hit, track, id);
    hit = relicNear(hit, length(b - float2(0.078, 0.048)) - 0.023, 14.0);
    hit = relicNear(hit, length(float2(b.x - 0.162, b.y)) - 0.021, 14.0);

    // Mirror the first octant about its bisector to repeat the settings
    // sixteen times without evaluating an angular function per step.
    float2 oct = abs(q.xy);
    oct = float2(max(oct.x, oct.y), min(oct.x, oct.y));
    float2 u = abs(float2(dot(oct, float2(0.92387953, 0.38268343)),
                          dot(oct, float2(-0.38268343, 0.92387953))));
    float2 spoke = float2(max(oct.x, u.x) - radius, min(oct.y, u.y));
    float2 bridge = float2(max(abs(spoke.x) - 0.15, 0.0), spoke.y);
    hit = relicNear(hit, length(float3(bridge, q.z)) - 0.043, 14.0);
    hit = relicNear(hit, length(float3(spoke, q.z)) - 0.092, 14.0);
    hit = relicNear(hit, length(float3(spoke, b.y - 0.07)) - 0.044, 15.0);

    if (id == 11.0)
    {
        // Eight pointed-arch bezels with an openwork silhouette. The two
        // circular arcs meet at a finial and cradle a suspended garnet.
        float2 eye = oct - float2(radius + 0.31, 0.0);
        float arc = length(eye + float2(0.0, 0.135)) - 0.223;
        hit = relicNear(hit, length(float2(arc, q.z)) - 0.023, 14.0);
        hit = relicNear(hit, length(float2(length(eye) - 0.077, q.z)) - 0.016, 14.0);
        hit = relicNear(hit, length(float3(eye, q.z)) - 0.068, 15.0);
        hit = relicNear(hit, length(float3(eye.x - 0.177, eye.y, q.z)) - 0.037, 14.0);
    }
    return hit;
}

// x = size, y = half-gap, z = hinge angle, w = axial separation.
// Position and distance use the same uniform scale. Folding on X and rotating
// either half are isometries, so tight bevels still march conservatively.
float4 relicMotion(float id, float t)
{
    float age = cfAge(t);
    float i = id - 12.0;
    float collapse = cfIn(t);
    float open = smoothstep(0.0, 0.34, age);
    float settle = smoothstep(0.35, 1.45, age);
    float size = 1.0 - (0.15 + 0.03 * i) * collapse;
    size += (0.30 + 0.05 * i) * open - 0.065 * settle;
    float gap = 0.22 * open + 0.09 * smoothstep(0.3, 3.8, age);
    float bend = (0.31 - 0.62 * i * i + 0.12 * i) * (open + 0.48 * settle);
    return float4(size, gap, bend, 0.2 * i * open);
}

float3 relicBrokenDial(float3 p, float a, float id, float4 motion)
{
    float3 q = relicDial(p, a, id);
    q.z -= motion.w;
    q.x = abs(q.x) - motion.y;
    q.xz = rot(q.xz, motion.z);
    return q / motion.x;
}

float2 relicBand(float2 hit, float3 p, float a, float t, float radius, float id)
{
    float4 motion = relicMotion(id, t);
    float3 q = relicBrokenDial(p, a, id, motion);
    float2 band = relicRing(float2(10.0, id), q, radius, id);
    if (motion.y > 0.0)
        band.x = max(band.x, -q.x);
    return relicNear(hit, band.x * motion.x, band.y);
}

float2 relicMap(float3 p, float t)
{
    float r = length(p);
    float2 hit = float2(r - cfRadius(t), 10.0);
    if (r < 0.55)
        return hit;
    // Outermost setting: 3.58 * 1.13 + 0.31 split + 0.20 axial drift.
    if (r > 4.75)
        return float2(r - 4.56, 14.0);

    float a = t * 0.261799388;
    hit = relicBand(hit, p, a, t, 3.04, 11.0);
    hit = relicBand(hit, p, a, t, 2.57, 12.0);
    return relicBand(hit, p, a, t, 2.10, 13.0);
}

// Distances to the two most prominent cell peaks. A jittered 3D lattice
// keeps the molten seams attached to the rotating surface across its poles.
float2 relicFaults(float3 p)
{
    float3 cell = floor(p);
    float3 f = frac(p);
    float2 d = 6.0;
    [unroll]
    for (int k = 0; k < 8; ++k)
    {
        float3 offset = float3(k & 1, (k >> 1) & 1, k >> 2);
        float3 h = frac((cell + offset) * float3(0.1031, 0.11369, 0.13787));
        h += dot(h, h.yzx + 19.19);
        float3 jitter = frac((h.xxy + h.yzz) * h.zyx) - 0.5;
        float3 delta = offset + jitter * 0.53 - f;
        float dist = dot(delta, delta);
        d = float2(min(d.x, dist), min(d.y, max(d.x, dist)));
    }
    return float2(sqrt(d.y) - sqrt(d.x), d.x);
}

float3 relicEclipse(float3 p, float3 n, float3 v, float a, float surge)
{
    p.xz = rot(p.xz, a);
    p.xy = rot(p.xy, -0.38);
    float convection = fbm(p * 2.7 + float3(sin(a), cos(a), 0.0));
    float ash = fbm(p * 13.0);
    float3 warp = float3(ash, convection, noise3(p * 7.1)) - 0.5;
    float2 fault = relicFaults(p * 1.83 + 0.56 * warp);
    float vein = abs(noise3(p * 5.7 + 1.8 * warp) - 0.48);
    float crack = min(fault.x, 1.9 * vein + 0.017);
    float plasma = exp2(-crack * (87.0 - 43.0 * surge));
    float ember = exp2(-crack * 15.0);
    float rim = 1.0 - saturate(dot(n, v));
    float corona = pow(rim, 3.2) * (0.45 + convection * 1.6);
    float heat = smoothstep(0.26, 0.74, convection + 0.28 * (ash - 0.5));
    float3 basalt = float3(0.012, 0.014, 0.022) * (0.33 + ash + fault.y);
    basalt += float3(0.06, 0.105, 0.15) * saturate(n.y) * ash * ash;
    float3 light = float3(1.0, 0.085, 0.004) * (ember + heat * heat * 0.18);
    light += float3(4.8, 1.28, 0.12) * plasma * (0.17 + 1.55 * heat);
    light += float3(8.0, 2.8, 0.42) * corona;
    light += float3(1.8, 1.3, 0.88) * surge * (plasma + corona);
    return basalt + light * (0.78 + 1.8 * surge);
}

// Graduations, diamond cartouches and a dark vitreous enamel channel.
float2 relicEtching(float3 q, float radius)
{
    float u = abs(length(q.xy) - radius);
    float dial = atan2(q.y, q.x) * 2.54647909;
    float x = abs(frac(dial + 0.5) - 0.5);
    float tooth = abs(frac(dial * 8.0 + 0.5) - 0.5);
    float ticks = (1.0 - smoothstep(0.055, 0.14, tooth)) * smoothstep(0.016, 0.037, u);
    float lozenge = abs((0.5 - x) * 0.215 + u - 0.042);
    float inlay = 1.0 - smoothstep(0.003, 0.011, lozenge);
    float channel = 1.0 - smoothstep(0.044, 0.057, u);
    return float2(channel * (1.0 - max(ticks, inlay)), inlay);
}

float3 relicShade(float3 p, float3 n, float3 v, float id, float t)
{
    float a = t * 0.261799388;
    float surge = pow(saturate(0.5 + 0.5 * cos(a - 4.1887902)), 13.0);
    float3 core = 0;
    if (id == 10.0)
    {
        // Sample in undistorted surface coordinates, even on the last sliver
        // before ignition, so the fault pattern contracts with the crust.
        float age = cfAge(t);
        float crush = cfIn(t);
        float flash = pow(crush, 6.0) * (1.0 - smoothstep(0.0, 0.42, age));
        float burst = smoothstep(0.0, 0.18, age) * (1.0 - smoothstep(0.28, 1.85, age));
        float3 crust = 1.65 * normalize(p);
        core = relicEclipse(crust, n, v, a, surge);
        float flame = fbm(crust * 3.0 - float3(0.0, age * 2.8, 0.0));
        core += float3(38.0, 34.0, 29.0) * flash;
        core += burst * (float3(5.0, 0.49, 0.04) + float3(20.0, 9.5, 1.2) * flame * flame);
    }

    float3 q = p;
    float2 etch = 0.0;
    if (id >= 11.0 && id <= 13.0)
    {
        q = relicBrokenDial(p, a, id, relicMotion(id, t));
        etch = relicEtching(q, 3.04 - 0.47 * (id - 11.0));
    }
    float patina = noise3(q * 12.0);
    float fleck = noise3(q * 92.0);
    float3 gold = lerp(float3(0.54, 0.22, 0.052), float3(1.0, 0.69, 0.28), patina);
    float3 metal = lerp(gold, float3(0.039, 0.048, 0.065), etch.x);
    float3 ray = reflect(-v, n);
    float facing = saturate(dot(n, v));
    float fresnel = pow(1.0 - facing, 4.0);
    float3 sky = float3(0.42, 0.70, 1.0);
    float3 furnace = float3(1.0, 0.28, 0.037);
    float3 inward = -normalize(p);
    float3 key = normalize(float3(-0.6, 0.83, -0.4));

    // Reflected clerestory windows, the lava below and the inner solar disc.
    float window = saturate(dot(ray, key));
    float slit = exp2(-65.0 * abs(ray.x - 0.58)) * smoothstep(-0.28, 0.5, ray.y);
    float solar = smoothstep(0.56, 0.91, dot(ray, inward));
    float3 env = sky * (1.4 * pow(window, 5.0) + 7.0 * pow(window, 62.0) + 3.5 * slit);
    env += furnace * (2.4 * pow(saturate(-ray.y), 4.0) + solar * (2.8 + 3.5 * surge));
    env += float3(2.7, 1.74, 0.63) * exp2(-38.0 * abs(ray.y + 0.27));
    float3 diffuse = 0.16 + 0.49 * saturate(dot(key, n));
    diffuse += furnace * (0.65 * saturate(-n.y) + (0.94 + surge) * saturate(dot(n, inward)));
    float3 result = metal * diffuse + lerp(metal, 0.92, fresnel) * env;
    result *= 0.81 + 0.35 * fleck;
    result += sky * (0.29 * fresnel);
    result += etch.y * float3(1.8, 0.62, 0.09) * (0.5 + surge);
    if (id == 15.0)
        result = 0.21 * result + float3(3.8, 0.37, 0.031) * facing * facing * (0.8 + surge);
    return id == 10.0 ? core : result;
}

#endif
