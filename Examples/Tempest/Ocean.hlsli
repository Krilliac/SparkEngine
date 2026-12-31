#ifndef TEMPEST_OCEAN_HLSLI
#define TEMPEST_OCEAN_HLSLI

// Ship-relative metres. The same displaced surface supports the hull and occludes it.
// Each wave uses omega = sqrt(g * length(k)) with another 6 m/s of encounter speed.
static const float4 seaKx = float4(0.009, -0.043, 0.109, -0.089);
static const float4 seaKz = float4(0.049, 0.072, 0.095, 0.260);
static const float4 seaAmplitude = float4(2.45, 1.75, 1.10, 0.60);

float seaFront(float2 xz, float t)
{
    return xz.y - 0.10 * xz.x + 40.0 * (t - 41.0);
}

// The steep lee of the converging packet follows a drawdown. Shorter cross seas
// scallop the lip. Moving the whole profile makes the encounter travel bow to stern.
float2 seaBreaker(float2 xz, float t)
{
    float age = t - 41.0;
    float q = seaFront(xz, t) + 2.6 * sin(0.052 * xz.x + 0.76 * age)
                             + 0.7 * sin(0.148 * xz.x - 1.25 * age);
    float crest = q * (q < 0.0 ? 1.0 / 17.0 : 1.0 / 36.0);
    float trough = (q + 37.0) / 21.0;
    float envelope = exp2(-age * age / 61.0 - xz.x * xz.x / 58000.0);
    return envelope * exp2(-float2(crest * crest, trough * trough));
}

// Per-in-flight-slot copy of the solver state. Match cell-centred sampling
// on the CPU. The far field remains the incident ocean.
StructuredBuffer<float> displacement : register(t0);
float response(float2 xz)
{
    float2 g=xz*.5+float2(39.5,63.5);
    if(any(g<0) || any(g>=float2(79,127))) return 0;
    uint2 cell=(uint2)g;
    uint i=cell.y*80+cell.x;
    float2 f=frac(g);
    return lerp(lerp(displacement[i],displacement[i+1],f.x),
                lerp(displacement[i+80],displacement[i+81],f.x),f.y);
}

float SeaHeight(float2 xz, float t)
{
    float4 phase = xz.x * seaKx + xz.y * seaKz + t * float4(0.993, 1.339, 1.761, 3.202)
                   + float4(2.1, 4.7, 0.5, 2.8);
    float4 s = sin(phase);
    // Bound second harmonics sharpen crests without shifting the mean sea level.
    float swell = dot(seaAmplitude, s + 0.22 * (s * s - 0.5));
    return response(xz) + stormControls.x * (swell + dot(seaBreaker(xz, t), float2(25.5, -4.6)));
}

// WaterPlayback appends three 48 x 32 x 88 cell-centred fields after the
// displaced ocean and deck history. The last interpolation cell includes
// the final grid centre (fraction = 1) without reading past the SRV.
static const uint seaFill = 80 * 128 + 4305;
static const uint seaSpray = seaFill + 48 * 32 * 88;
static const uint seaVertical = seaSpray + 48 * 32 * 88;

float seaVolume(float3 p, uint field)
{
    float3 g = clamp((p + float3(47, 19, 87)) * 0.5, 0.0, float3(47, 31, 87));
    uint3 cell = min((uint3)g, uint3(46, 30, 86));
    float3 f = g - cell;
    uint i = field + cell.x + 48 * (cell.y + 32 * cell.z);
    uint j = i + 48 * 32;
    float4 left = float4(displacement[i], displacement[i + 48], displacement[j], displacement[j + 48]);
    float4 right = float4(displacement[i + 1], displacement[i + 49], displacement[j + 1], displacement[j + 49]);
    float4 x = lerp(left, right, f.x);
    float2 xy = lerp(x.xz, x.yw, f.y);
    return lerp(xy.x, xy.y, f.z);
}

float seaWeight(float3 p)
{
    float3 edge = float3(47, 31, 87) - abs(p - float3(0, 12, 0));
    return cameraAngles.w * smoothstep(0.0, 8.0, min(edge.x, edge.z)) * smoothstep(0.0, 4.0, edge.y);
}

// Blend the implicit functions in the boundary sponge. In the interior
// there is no height test, so cavities and overturned lips remain open.
float seaLevel(float3 p, float t)
{
    float fill = seaVolume(p, seaFill) - 0.5;
    float weight = seaWeight(p);
    [branch]
    if (weight < 1.0)
        fill = lerp(clamp(0.5 * (SeaHeight(p.xz, t) - p.y), -0.5, 0.5), fill, weight);
    return fill;
}

float3 seaNormal(float3 p, float t, float3 fallback)
{
    // A half-cell central difference spans interpolation knots. Keep the
    // signed vertical component on the undersides of detached sheets.
    float2 e = float2(1, 0);
    float3 n = float3(seaLevel(p - e.xyy, t) - seaLevel(p + e.xyy, t),
                      seaLevel(p - e.yxy, t) - seaLevel(p + e.yxy, t),
                      seaLevel(p - e.yyx, t) - seaLevel(p + e.yyx, t));
    float norm2 = dot(n, n);
    return norm2 > 1e-6 ? n * rsqrt(max(norm2, 1e-6)) : fallback;
}

// Smooth value noise and its analytic gradient. A single set of lattice samples
// contributes both to the capillary normals and to the torn edges of the foam.
float3 seaNoise(float2 p)
{
    float2 f = frac(p);
    float2 a = f * f * (3.0 - 2.0 * f);
    float4 h = frac(dot(floor(p), float2(0.1031, 0.11369)) + float4(0, 0.1031, 0.11369, 0.21679));
    h *= h + 33.33;
    float4 v = frac(2.0 * h * h);
    float2 g = float2(lerp(v.y - v.x, v.w - v.z, a.y), lerp(v.z - v.x, v.w - v.y, a.x));
    return float3(lerp(lerp(v.x, v.y, a.x), lerp(v.z, v.w, a.x), a.y), 6.0 * f * (1.0 - f) * g);
}

// Partial Kelvin wake, turbulent prop wash and the bow sheet. Advect the foam
// aft in vessel coordinates while the diverging shoulders stay attached to the bow.
float seaWake(float2 p, float eddy)
{
    float aft = 79.0 - p.y;
    float beam = abs(p.x);
    float shoulder = min(14.0, max(0.0, aft) * 0.46);
    float rail = beam - shoulder - 0.052 * max(aft - 30.0, 0.0) + eddy * 3.8;
    float wash = exp2(-rail * rail / (9.0 + max(0.0, aft) * 0.085));
    float arm = beam - 0.354 * aft + eddy * 2.5;
    float kelvin = exp2(-arm * arm / 56.0) * (0.5 + 0.5 * cos(1.55 * arm));
    float prop = smoothstep(146.0, 168.0, aft) * exp2(-beam * beam / (120.0 + abs(aft) * 0.42));
    return smoothstep(-4.0, 7.0, aft) * exp2(-abs(aft) / 270.0) *
           (1.1 * wash + 0.53 * kelvin + 0.96 * prop);
}

// Keep the diffuse light on foam separate from the reflected lobe on water.
float2 seaLamp(float3 toLamp, float3 reflection)
{
    float range2 = max(0.1, dot(toLamp, toLamp));
    float glint = saturate(dot(reflection, toLamp * rsqrt(range2)));
    float falloff = (115.0 / (range2 + 48.0)) * saturate(toLamp.y * 0.4);
    return falloff * float2(1.0, 0.048 + 2.2 * pow(glint, 33.0));
}

float2 seaRailLights(float3 p, float3 reflection)
{
    // World-space axes of the rolling deck, inverse to the camera transform in sampleStorm.
    float2 s, c;
    sincos(hullPose.yz, s, c);
    float3 across = float3(c.y, -s.y * c.x, s.y * s.x);
    float3 up = float3(s.y, c.y * c.x, -c.y * s.x);
    float3 along = float3(0.0, s.x, c.x);
    float3 toOrigin = float3(0.0, hullPose.x, 0.0) - p;

    // Match shipTopsides: nine lamps per rail from z=-60 to +36 m.
    // Blend the evaluated lobes, so the highlights stay anchored to the fixtures.
    float station = clamp(-dot(toOrigin, along) / 12.0, -5.0, 3.0);
    float aft = min(floor(station), 2.0);
    float f = smoothstep(0.0, 1.0, station - aft);
    float3 base = toOrigin + 8.27 * up + (12.0 * aft) * along;
    float3 port = base - 13.7 * across;
    float3 starboard = base + 13.7 * across;
    float3 spacing = 12.0 * along;
    float2 left = lerp(seaLamp(port, reflection), seaLamp(port + spacing, reflection), f);
    float2 right = lerp(seaLamp(starboard, reflection), seaLamp(starboard + spacing, reflection), f);
    return lerp(left, right, smoothstep(-13.7, 13.7, -dot(toOrigin, across)));
}

struct seaPath
{
    float front;
    float second;
    float firstLength;
    float wetLength;
    float sprayTransmission;
    float3 sprayRadiance;
};

seaPath seaEmpty()
{
    seaPath path = {1e5, 1e5, 0.0, 0.0, 1.0, float3(0, 0, 0)};
    return path;
}

// Raster stores the opacity over 2 m. Convert to the actual air segment,
// then composite from front to back. Lighting detail only modulates light
// scattered by simulated droplets and cannot produce spray in empty cells.
void seaScatter(float3 p, float3 rd, float t, float flash, float opacity, float metres, inout seaPath path)
{
    float a = 1.0 - pow(max(1e-5, 1.0 - opacity), 0.5 * metres);
    float2 wind = p.xz + float2(-2.6, 6.0) * t + float2(0.65, -0.91) * p.y;
    // Let close spray catch small, bright glints. Fade this band when its
    // footprint becomes subpixel. Extinction remains the measured opacity.
    float close = 1.0 - smoothstep(0.075, 0.25, distance(p, earPosition.xyz) / shot.z);
    float plume = mistT(wind * float2(1.6, 0.7));
    float flecks = mistT(wind * float2(4.8, 3.9) + 0.83 * plume);
    float breakup = 1.0 + 1.18 * (plume - 0.5) + close * (2.4 * smoothstep(0.61, 0.91, flecks) - 0.32);
    float moon = saturate(dot(rd, normalize(float3(-0.4, 0.6, 0.55))));
    float3 light = float3(0.36, 0.52, 0.68) * (0.68 + 1.7 * pow(moon, 8.0));
    light += flash * float3(1.1, 1.5, 1.85);
    light += seaRailLights(p, -rd).x * float3(0.36, 0.15, 0.035);
    path.sprayRadiance += path.sprayTransmission * a * light * breakup;
    path.sprayTransmission *= 1.0 - a;
}

// Follow every air/liquid crossing until the water is optically thick.
// The longest chord through the grid is under 208 m. One metre per step
// gives two samples per voxel and a fixed upper bound even at the horizon.
seaPath seaMarch(float3 ro, float3 rd, float t, float flash, float2 span)
{
    seaPath path = seaEmpty();
    float lo = span.x;
    float3 start = ro + rd * lo;
    float fill = seaLevel(start, t);
    float spray = seaVolume(start, seaSpray) * seaWeight(start);
    if (fill >= 0)
        path.front = lo;
    [loop]
    for (int stepIndex = 0; stepIndex < 208 && lo < span.y; ++stepIndex)
    {
        float hi = min(span.y, lo + 1.0);
        float3 p = ro + rd * hi;
        float nextFill = seaLevel(p, t);
        float wet = fill >= 0 ? hi - lo : 0.0;
        if ((fill >= 0) != (nextFill >= 0))
        {
            float crossing = lerp(lo, hi, fill / (fill - nextFill));
            if (fill < 0 && path.second > hi)
            {
                // Refine the two visible entries. A trilinear field is
                // generally cubic along the ray, even within one cell.
                float mid = seaLevel(ro + rd * crossing, t);
                if (mid > 0)
                    crossing = lerp(lo, crossing, fill / (fill - mid));
                else
                    crossing = lerp(crossing, hi, -mid / (nextFill - mid + 1e-7));
                if (path.front > hi)
                    path.front = crossing;
                else
                    path.second = crossing;
            }
            wet = fill >= 0 ? crossing - lo : hi - crossing;
        }
        // Spray behind the first surface cannot veil its specular lobe.
        if (path.front > lo && path.sprayTransmission > 0.002)
        {
            float nextSpray = seaVolume(p, seaSpray) * seaWeight(p);
            float air = min(hi, path.front) - lo;
            float alpha = lerp(spray, nextSpray, 0.5 * air / max(1e-5, hi - lo));
            [branch]
            if (alpha > 1e-5)
                seaScatter(ro + rd * (lo + 0.5 * air), rd, t, flash, alpha, air, path);
            spray = nextSpray;
        }
        // The first interval can be an airborne sheet with deep water
        // visible through it. Do not add that depth to the sheet itself.
        if (path.second > hi)
            path.firstLength += wet;
        path.wetLength += wet;
        if (path.wetLength >= 16.0)
            break;
        fill = nextFill;
        lo = hi;
    }
    return path;
}

float3 seaShade(float3 p, float3 rd, float t, float flash, float distanceToEye,
                float weight, float wetLength, float airGap, float3 behind)
{
    float2 xz = p.xz;
    float2 e = float2(0.10, 0.0);
    float heightAtXZ = SeaHeight(xz, t);
    if (weight <= 0)
        p.y = heightAtXZ;
    float2 slope = (float2(SeaHeight(xz + e.xy, t), SeaHeight(xz + e.yx, t)) - heightAtXZ) / e.x;
    float breaker = stormControls.x * seaBreaker(xz, t).x;
    float swell = p.y - 25.5 * breaker;
    float3 base = normalize(float3(-slope.x, 1.0, -slope.y));
    float velocity = 0.0;
    [branch]
    if (weight > 0.0)
    {
        float3 resolved = seaNormal(p, t, base);
        base = normalize(lerp(base, resolved, smoothstep(0.0, 0.4, weight)) + 1e-6 * resolved);
        velocity = seaVolume(p, seaVertical);
    }

    // Dispersive chop and a wind-stretched capillary band. Fade subpixel detail
    // in the distance without screen derivatives inside the divergent ray loop.
    float2 drift = xz + float2(-1.6, 8.3) * t + weight * p.y * float2(0.49, -0.63);
    float3 eddy = seaNoise(drift * float2(0.18, 0.105));
    float3 lace = seaNoise((drift + 1.5 * eddy.yz) * 0.78);
    float3 grain = seaNoise((drift + float2(0.4, 0.83) * t + lace.yz * 0.18) * float2(4.3, 2.2));
    float4 chop = sin(xz.x * float4(0.33, -0.59, 1.96, -2.6) + xz.y * float4(0.72, 1.32, 1.45, 3.87)
                      + t * float4(7.11, 11.69, 13.59, 29.98) + 1.15 * eddy.x);
    float fine = 1.0 - smoothstep(32.0, 205.0, distanceToEye);
    float mid = 1.0 - smoothstep(160.0, 670.0, distanceToEye);
    float2 ripples = float2(0.052, 0.115) * chop.x + float2(-0.043, 0.094) * chop.y;
    ripples += mid * (float2(0.065, 0.048) * chop.z + float2(-0.035, 0.054) * chop.w + 0.096 * lace.yz);
    ripples += 0.088 * fine * grain.yz;
    float2 detail = stormControls.y * (ripples + 0.07 * eddy.yz);
    float3 n = normalize(base - float3(detail.x, 0, detail.y) * lerp(base.y, 1.0, weight));
    float3 reflection = reflect(rd, n);
    float3 moon = normalize(float3(-0.4, 0.6, 0.55));
    float incidence = saturate(dot(n, -rd));
    float fresnel = 0.021 + 0.979 * pow(1.0 - incidence, 5.0);
    float lit = saturate(dot(n, moon));
    float shine = saturate(dot(reflection, moon));
    float3 irradiance = float3(0.29, 0.43, 0.62) + flash * float3(1.35, 1.64, 2.0);

    // Approximate a rough, cloud-filtered environment with a broad silver track
    // and a narrower moon image. Rays reflected into other swells lose the sky.
    float horizon = 1.0 - saturate(reflection.y);
    float3 skyLight = lerp(float3(0.032, 0.078, 0.16), float3(0.25, 0.37, 0.48), horizon * horizon);
    skyLight += flash * float3(0.9, 1.23, 1.52);
    skyLight = lerp(float3(0.018, 0.052, 0.083), skyLight, smoothstep(-0.32, 0.22, reflection.y));
    float3 specular = irradiance * (0.58 * pow(shine, 21.0) + 4.5 * pow(shine, 290.0));
    float transmission = saturate(0.17 * swell + 0.74 * breaker) * saturate(dot(rd, moon) + 0.45);
    float3 water = float3(0.008, 0.043, 0.070) * (0.48 + lit + flash * 3.1);
    water += float3(0.018, 0.25, 0.29) * transmission * (0.56 + flash);
    // Beer-Lambert attenuation along the liquid intervals only. Through a
    // thin lip the ship, ocean or sky remains visible beneath the reflection.
    float sheet = weight * smoothstep(0.0, 0.85, airGap) * (1.0 - smoothstep(0.7, 5.0, wetLength));
    float3 extinction = lerp(float3(0.78, 0.36, 0.30), float3(0.31, 0.15, 0.11), sheet);
    float3 through = weight * exp(-extinction * wetLength);
    water = lerp(water, behind, through);
    water = lerp(water, skyLight, fresnel) + specular * (0.065 + fresnel);

    float2 lamps = seaRailLights(p, reflection);
    float3 amber = float3(1.0, 0.41, 0.095);
    water += amber * lamps.y;

    float wake = seaWake(xz, eddy.x - 0.5);
    float churn = smoothstep(1.35, 4.7, swell) + smoothstep(0.31, 0.68, slope.y) * 0.48;
    float lip = smoothstep(0.58, 0.98, breaker);
    float turbulence = 0.44 * eddy.x + 0.34 * lace.x + 0.22 * lerp(0.5, grain.x, fine);
    float coverage = 0.84 * churn + 1.08 * lip + wake + 1.27 * (turbulence - 0.5);
    float tumbling = smoothstep(1.2, 7.5, abs(velocity)) * (1.0 - 0.52 * saturate(base.y));
    float lipFoam = smoothstep(0.0, 0.76, 0.76 - base.y);
    coverage = lerp(coverage, wake + 0.26 * churn + 0.44 * lip + 0.49 * lipFoam
                    + 0.88 * tumbling + 1.42 * (turbulence - 0.5), weight);
    // Air entrainment follows the resolved pressure front. Fine ripples are
    // shaded below the solver spacing, with no extra forcing of the bodies.
    float dh=response(xz);
    float2 grad=.5*float2(response(xz+float2(1,0))-response(xz-float2(1,0)),
                         response(xz+float2(0,1))-response(xz-float2(0,1)));
    float circulation=smoothstep(.014,.24,length(grad)+.16*abs(dh));
    float foam = smoothstep(0.45, 0.98, coverage+circulation*(.21+.58*turbulence));
    water+=float3(.018,.115,.12)*circulation*lit*(1.0 - sheet);
    float vein=seaNoise(drift*1.38+eddy.yz*2.8).x;
    foam*=.66+.34*smoothstep(.08,.56,vein);
    // A wake below a free sheet should not paint an opaque cap on it.
    foam *= lerp(1.0, (0.12 + 0.46 * tumbling) * smoothstep(0.18, 0.8, vein), sheet);
    float3 froth = irradiance * (0.36 + 0.54 * lit) * (0.54 + turbulence) + amber * (0.28 * lamps.x);

    // Look through a thin windblown sheet above the surface. Sample in world
    // space so spray can drift over the darker water ahead of a breaking wave.
    float3 mist = p - rd * min(2.3, 0.5 * distanceToEye);
    float height = max(0.0, mist.y - SeaHeight(mist.xz, t));
    float2 wind = mist.xz + float2(-4.2, 15.0) * t + height * float2(-0.8, 1.5);
    float spindrift = smoothstep(0.36, 0.87, seaNoise(wind * float2(0.68, 0.12) + eddy.yz).x);
    float spray = spindrift * saturate(lip + wake + circulation + 0.44 * churn) * exp2(-height * 1.15);
    return lerp(lerp(water, froth, foam), irradiance * 1.25, spray * 0.52 * (1.0 - weight));
}

// Clip first to the ordinary swell slab or to the moving breaker's narrow strip.
// The ship already bounds the ray, so no hit behind its first surface can win.
float seaDistance(float3 ro, float3 rd, float t, float startRay, float limit)
{
    float endRay = min(limit, 3200.0);
    float down = max(-rd.y, 0.00001);
    float age = t - 41.0;
    float envelope = exp2(-age * age / 61.0);
    float slab=7.0*stormControls.x+3.0;
    float ceiling = slab + 25.5 * envelope * stormControls.x;
    if (rd.y > 0.00001)
        endRay = min(endRay, (ceiling - ro.y) / rd.y);

    float across = rd.z - 0.10 * rd.x;
    float front = seaFront(ro.xz, t);
    float2 interval = (float2(-85.0, 130.0) - front) / (abs(across) > 0.00001 ? across : 0.00001);
    float entry = max(0.0, min(interval.x, interval.y));
    float exitRay = max(interval.x, interval.y);
    float start = max(0.0, (ro.y - slab) / down);
    float packetStart = max(entry, (ro.y - ceiling) / down);
    if (packetStart < exitRay)
        start = min(start, packetStart);
    start = max(start, startRay);
    if (start >= endRay)
        return 1e5;

    // Project a slope bound along the ray. Short steps near tangencies retain
    // silhouettes, while distant grazing rays advance by a few pixel footprints.
    float swellRate = dot(abs(seaKx * rd.x + seaKz * rd.z), seaAmplitude) * 1.22 * stormControls.x;
    float packetRate = stormControls.x * envelope * (1.15 * abs(across) + 0.39 * abs(rd.x));
    float lo = start;
    float above = 0.0;
    float hi = start;
    float below = -1.0;
    [loop]
    for (int stepIndex = 0; stepIndex < 192; ++stepIndex)
    {
        float3 p = ro + rd * hi;
        float gap = p.y - SeaHeight(p.xz, t);
        if (gap <= 0.0)
        {
            below = -gap;
            break;
        }
        if (hi >= endRay)
            return 1e5;

        lo = hi;
        above = gap;
        float rate = swellRate + (hi >= entry && hi <= exitRay ? packetRate : 0.0);
        // Respect the +/-3 m local height envelope before taking large steps.
        float safeGap=max(0.0,gap+response(p.xz)-3.0);
        float advance=max(min(6.0,0.32+.012*hi),safeGap/max(.05,rate-rd.y));
        float localRate=rate+3.0*(abs(rd.x)+abs(rd.z));
        advance=max(advance,gap/max(.05,localRate-rd.y));
        if(abs(p.x)>83 || abs(p.z)>131)
            advance=max(advance,min(max(0,max(abs(p.x)-80,abs(p.z)-128)),gap/max(.05,rate-rd.y)));
        if (hi < entry)
            advance = min(advance, entry - hi + 0.01);
        if (hi > exitRay && p.y > slab)
            advance = max(advance, (p.y - slab) / down);
        hi = min(endRay, hi + advance);
    }
    if (below < 0.0)
        return 1e5;

    // Keep a bracket even for the steep front, then interpolate the final root.
    [unroll]
    for (int refine = 0; refine < 4; ++refine)
    {
        float probe = lerp(lo, hi, clamp(above / max(above + below, 0.00001), 0.12, 0.88));
        float3 p = ro + rd * probe;
        float gap = p.y - SeaHeight(p.xz, t);
        if (gap > 0.0)
        {
            lo = probe;
            above = gap;
        }
        else
        {
            hi = probe;
            below = -gap;
        }
    }
    return lerp(lo, hi, above / max(above + below, 0.00001));
}

#endif
