#ifndef wxWeatherIncluded
#define wxWeatherIncluded

// A cell's four XZ corners travel together. Interpolate between two such
// slices so a ray crosses a continuous 3D field, even through the cloud base.
float4 wxCorners(uint seed)
{
    uint4 v = seed + uint4(0u, 1u, 241u, 242u);
    v = v * 747796405u + 2891336453u;
    v = ((v >> 16u) ^ v) * 2246822519u;
    return float4(v >> 8u) * (1.0 / 16777216.0);
}

float wxNoise(float3 p)
{
    uint3 cell = asuint(int3(floor(p)));
    uint seed = cell.x + 241u * cell.z + 65537u * cell.y;
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float4 plane = lerp(wxCorners(seed), wxCorners(seed + 65537u), f.y);
    float2 row = lerp(plane.xy, plane.zw, f.z);
    return lerp(row.x, row.y, f.x);
}

// Heights in km. Low scud shears away from the anvil. The two broad
// octaves are shared with the shorter, coarser march toward the moon.
float wxBody(float3 p)
{
    float base = smoothstep(.68, 1.12, p.y) * (1.0 - smoothstep(1.71, 2.62, p.y));
    float3 q = p * float3(1.18, 1.6, 1.18);
    float bank = wxNoise(q);
    float billow = wxNoise(q.zxy * 2.23 + 13.7);
    return .62 * bank + .27 * billow + .11 * .5 - .385 - .31 * (1.0 - base);
}

float3 wxClouds(float3 rd, float t, float3 moon, float3 source, float flash, float3 background)
{
    float start = .68 / rd.y;
    float stride = (min(10.0, 2.62 / rd.y) - start) / 18.0;
    float2 drift = float2(.031, .011) * (t * stormControls.y);
    float forward = pow(saturate(dot(rd, moon)), 9.0);
    float3 scattered = 0.0;
    float transmission = 1.0;
    // Stable, small spatial dither breaks up the undersampled far horizon.
    float jitter = .25 + .5 * rndT(floor(rd.xz * 1840.0));
    [loop]
    for (int i = 0; i < 18; ++i)
    {
        float distanceKm = start + (float(i) + jitter) * stride;
        float3 world = rd * distanceKm;
        float3 p = world;
        p.xz += drift * (1.18 - .19 * p.y);
        p.x += .33 * p.y;
        float field = wxBody(p);
        if (field < -.06)
            continue;

        float ridge = wxNoise(p * 6.3 + float3(0, .022 * t, 0));
        float detail = wxNoise(p.zxy * 14.1);
        float density = smoothstep(-.028, .224, field + .081 * (ridge - .5) + .029 * (detail - .5));
        density *= smoothstep(.68, .81, p.y) * (1.0 - smoothstep(2.39, 2.62, p.y));
        float alpha = 1.0 - exp2(-density * stride * 6.2);

        // Single scattering with local self-shadow and a diffuse floor.
        float3 probe = p + moon * .24;
        probe.xz += (.24 * moon.y) * (float2(.33, 0) - .19 * drift);
        float occlusion = saturate(wxBody(probe) * 4.9);
        float rim = exp2(-4.8 * occlusion) * (1.0 - .52 * density);
        float3 ambient = float3(.012, .027, .055) * (.64 + .57 * world.y);
        float3 lit = ambient + float3(.19, .3, .43) * rim * (.48 + 2.45 * forward);
        float3 toBolt = world - source;
        float pulse = flash * (.36 + 3.8 / (.65 + dot(toBolt, toBolt)));
        lit += float3(.49, .66, 1.0) * pulse * (.45 + .93 * rim);
        scattered += transmission * alpha * lit;
        transmission *= 1.0 - alpha;
        if (transmission < .016)
            break;
    }

    // Project gaps at the cloud base onto the marine aerosol below it.
    float shafts = 0.0;
    [unroll]
    for (int j = 0; j < 3; ++j)
    {
        float3 mist = rd * ((.17 + float(j) * .27) / rd.y);
        float3 cover = mist + moon * ((1.1 - mist.y) / moon.y);
        cover.xz += drift * .971;
        cover.x += .363;
        shafts += 1.0 - smoothstep(-.07, .094, wxBody(cover));
    }
    float3 rays = float3(.034, .059, .086) * (.22 + 1.5 * forward) * shafts;
    return scattered + transmission * background + rays;
}

float wxLeader(float h, float seed)
{
    return -.145 * h + .079 * (mistT(float2(h * 23, seed)) - .5)
           + .032 * (mistT(float2(h * 82, seed + 4)) - .5)
           + .014 * (mistT(float2(h * 305, seed + 11)) - .5);
}

float wxLightning(float h, float x, float seed)
{
    float d = abs(x - wxLeader(h, seed));
    float glow = 19.0 * exp2(-d * 1140.0) + 1.46 * exp2(-d * 67.0) + .36 * exp2(-d * 13.0);
    // Each tributary starts at the actual trunk, including its fine displacement.
    [unroll]
    for (int k = 0; k < 5; ++k)
    {
        float root = .11 + .035 * float(k);
        float u = root - h;
        float signX = (k % 2 == 0) ? 1.0 : -1.0;
        float reach = .059 + .12 * rndT(float2(seed, k));
        float bend = wxLeader(u, seed + 23 + k) - wxLeader(0, seed + 23 + k);
        float fork = wxLeader(root, seed) + signX * (.68 * u + .69 * bend);
        float fade = smoothstep(-.001, .003, u) * (1.0 - smoothstep(.33 * reach, reach, u));
        glow += fade * (4.8 * exp2(-abs(x - fork) * 1560) + .23 * exp2(-abs(x - fork) * 124));
    }
    return glow * (1.0 - smoothstep(.19, .32, h));
}

float3 Sky(float3 rd, float t, float flash)
{
    float3 haze = float3(.105, .175, .235) * (1.0 + 3.0 * flash);
    if (rd.y <= 0.0)
        return haze;

    float3 moon = normalize(float3(-.4, .6, .55));
    float2 axis = normalize(t < 15 ? float2(-.34, -.94) : t < 30 ? float2(.27, .96)
                            : t < 39 ? float2(-.48, .89) : float2(-.98, .19));
    float3 source = float3(axis.x * 4.6, 1.18, axis.y * 4.6);
    float3 sky = haze;
    if (rd.y > .068)
    {
        float halo = pow(saturate(dot(rd, moon)), 13);
        float3 clear = float3(.034, .074, .147) + float3(.36, .51, .69) * halo;
        clear += float3(.36, .54, .84) * flash;
        float3 clouds = wxClouds(rd, t, moon, source, flash, clear);
        sky = lerp(haze, clouds, smoothstep(.068, .225, rd.y));
    }
    float toward = dot(rd.xz, axis);
    if (flash > .002 && toward > .82 && rd.y < .32)
    {
        float x = dot(rd.xz, float2(axis.y, -axis.x));
        float seed = t < 15 ? 41 : t < 30 ? 19 : t < 39 ? 77 : 8;
        float bolt = wxLightning(rd.y, x, seed) * smoothstep(.82, .93, toward);
        sky += float3(.54, .76, 1.0) * flash * bolt;
    }
    return sky;
}

// A flattened spherical cap refracts rays inward. The lower rim catches
// the sky and the upper pinprick reflects the bridge instrument lights.
float2 wxBead(float2 local, float amount, float lens, inout float3 glints)
{
    float r2 = dot(local, local);
    float mask = amount * (1.0 - smoothstep(.69, 1.08, r2));
    float2 spec = local - float2(-.32, .5);
    float rim = smoothstep(.35, .84, r2) * saturate(.24 - local.y);
    glints += mask * (float3(.24, .38, .49) * rim
                      + float3(.69, .48, .24) * exp2(-dot(spec, spec) * 42.0));
    return -local * (mask * lens);
}

// Rivulets follow a fixed path on the pane. A head accelerates down it,
// leaving a narrowing, beaded thread which drains as the head moves away.
float2 wxRunoff(float2 uv, float t, float scale, float seed, inout float washed, inout float3 glints)
{
    float column = (uv.x - .042 * uv.y) * scale + seed;
    float lane = floor(column);
    float n = rndT(float2(lane, seed));
    float phase = frac(n * 11.9 + t * (.13 + .23 * n));
    float headY = .66 - 2.02 * phase * (.67 + .33 * phase);
    float y = uv.y - headY;
    float drift = mistT(float2(uv.y * 9, lane + seed));
    float ripple = mistT(float2(uv.y * 38, lane + seed));
    float lateral = frac(column) - .5 + .28 * (n - .5) + .34 * (drift - .5) + .09 * (ripple - .5);
    float radius = .055 + .05 * n;
    float2 cap = float2(lateral, y * scale * .58) / radius;
    cap.x *= 1.0 + .85 * saturate(cap.y);
    float2 offset = wxBead(cap, 1.0, .016, glints);
    float trail = smoothstep(.0, .013, y) * (1.0 - smoothstep(.036, .49 + .22 * n, y));
    float width = radius * (.24 + .45 * ripple + .21 * exp2(-max(y, 0.0) * 23.0));
    float edge = lateral / width;
    float stream = trail * (1.0 - smoothstep(.68, 1.23, abs(edge)));
    washed = max(washed, trail * (1.0 - smoothstep(.09, .18, abs(lateral))));
    glints += float3(.11, .19, .27) * (stream * abs(edge) * (.57 + .41 * edge));
    return offset - stream * float2(.009 * edge, .0017 * (ripple - .5));
}

float2 GlassOffset(float2 uv, float t, out float3 glints)
{
    glints = 0.0;
    float washed = 0.0;
    float2 offset = wxRunoff(uv, t, 12.0, 11.0, washed, glints);
    offset += wxRunoff(uv, t, 21.0, 39.0, washed, glints);

    // Pinned spray beads gather, creep and release at independent times.
    [unroll]
    for (int k = 0; k < 2; ++k)
    {
        float2 p = uv * (k == 0 ? 28.0 : 67.0) + 8.3 * k;
        float2 cell = floor(p);
        float n = rndT(cell);
        float age = frac(t * (.14 + .21 * n) + rndT(cell + 4.2));
        float wet = smoothstep(.01, .068, age) * (1.0 - smoothstep(.67, 1.0, age));
        wet *= smoothstep(.21, .53, n) * (1.0 - washed);
        float2 center = float2(.22, .30) + float2(.56, .47) * float2(rndT(cell - 6.8), rndT(cell + 12.2));
        center.y -= .105 * age * age;
        float radius = .052 + .14 * n * wet;
        float2 bead = (frac(p) - center) / radius;
        bead.y *= .89;
        offset += wxBead(bead, wet, k == 0 ? .011 : .005, glints);
    }
    return clamp(offset, -.018, .018);
}

#endif
