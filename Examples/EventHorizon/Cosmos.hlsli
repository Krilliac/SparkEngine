// World lengths are Schwarzschild radii. The caller owns exposure, bloom and display transfer.
#ifndef EVENT_HORIZON_COSMOS
#define EVENT_HORIZON_COSMOS

RWTexture2D<float4> DiskOut : register(u0);
Texture2D<float4> DiskMap : register(t3);
SamplerState WrapSampler : register(s0);

static const float OrbitPi = 3.14159265359;
static const float LogDiskSpan = 2.5849625; // log2(12 / 2)

float OrbitHash(uint seed)
{
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    return float((seed ^ (seed >> 16)) >> 8) * (1.0 / 16777216.0);
}

// Periodic azimuth, open log-radius. Wrap the lattice itself, including the two warp fields.
float PlasmaNoise(float2 uv, uint columns, float rows)
{
    float2 p = uv * float2(columns, rows);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    uint2 cell = asuint(int2(floor(p)));
    uint a = cell.x & (columns - 1u);
    uint b = (cell.x + 1u) & (columns - 1u);
    uint lineSeed = cell.y * 65537u;
    float lower = lerp(OrbitHash(a + lineSeed), OrbitHash(b + lineSeed), f.x);
    float upper = lerp(OrbitHash(a + lineSeed + 65537u), OrbitHash(b + lineSeed + 65537u), f.x);
    return 2.0 * lerp(lower, upper, f.y) - 1.0;
}

float4 PlasmaField(float2 uv, float phase, float rotation, float clockTime)
{
    // Wound-in spiral arms, with two overlapping flow intervals to bound differential shear.
    uv.x -= 0.026 * clockTime + rotation * phase + 0.32 * uv.y;
    uv.y += 0.006 * clockTime + 0.022 * phase;
    float shear = PlasmaNoise(uv, 8, 10) + 0.42 * PlasmaNoise(uv + 0.13, 16, 25);
    float curl = PlasmaNoise(uv + 0.64, 16, 14);
    uv += Turbulence * float2(0.012 * curl, 0.025 * shear + 0.005 * curl);
    float knots = PlasmaNoise(uv, 16, 33) + 0.48 * PlasmaNoise(uv, 32, 67);
    uv.y += 0.0045 * Turbulence * knots;
    float threads = PlasmaNoise(uv, 32, 112) + 0.4 * PlasmaNoise(uv, 64, 213);
    float fine = PlasmaNoise(uv + 0.17, 128, 239);
    float hotEdge = exp2(-12.0 * abs(threads + 0.09 * fine));
    float body = exp2(1.55 * knots + 0.63 * shear);
    float emission = body * (0.47 + 2.35 * hotEdge) * exp2(0.8 * threads + 0.57 * fine);
    // Full and band-limited emission, temperature perturbation and column density.
    return float4(emission, body, 0.22 * knots + 0.33 * hotEdge, saturate(0.61 + 0.35 * knots + 0.13 * shear));
}

[numthreads(8, 8, 1)]
void DiskCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= 1024u || id.y >= 512u)
        return;

    float2 uv = (float2(id.xy) + 0.5) / float2(1024.0, 512.0);
    float clockTime = (Flags & 8u) ? 0.0 : Time;
    float phase = frac(clockTime / 7.0) - 0.5;
    float offsetPhase = frac(phase + 1.0) - 0.5;
    float rotation = 0.97 * exp2(-1.5 * LogDiskSpan * uv.y);
    float4 a = PlasmaField(uv, phase, rotation, clockTime);
    float4 b = PlasmaField(uv, offsetPhase, rotation, clockTime);
    DiskOut[id.xy] = lerp(b, a, 0.5 + 0.5 * cos(2.0 * OrbitPi * phase));
}

uint SkyCell(float3 p)
{
    uint3 cell = asuint(int3(floor(p)));
    return cell.x + 13007u * cell.y + 1610612741u * cell.z;
}

float NebulaNoise(float3 p)
{
    uint a = SkyCell(p);
    uint b = a + 1610612741u;
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float4 left = float4(OrbitHash(a), OrbitHash(a + 13007u), OrbitHash(b), OrbitHash(b + 13007u));
    float4 right = float4(OrbitHash(a + 1u), OrbitHash(a + 13008u), OrbitHash(b + 1u), OrbitHash(b + 13008u));
    float4 rows = lerp(left, right, f.x);
    float2 planes = lerp(rows.xz, rows.yw, f.y);
    return lerp(planes.x, planes.y, f.z) - 0.5;
}

// A jittered 3D lattice avoids latitude compression, poles and cubemap seams. Each point
// fades completely inside its own cell. Broaden its footprint where the lens minifies stars.
float3 StarShell(float3 ray, float scale, float radius, float footprint)
{
    float3 p = ray * scale + float3(2.72, 8.15, 4.13);
    uint seed = SkyCell(p) * 7u;
    float3 offset = float3(OrbitHash(seed), OrbitHash(seed + 1u), OrbitHash(seed + 2u)) - 0.5;
    float3 delta = frac(p) - 0.5 - 0.52 * offset;
    float d2 = dot(delta, delta);
    float width2 = radius * radius + 0.23 * scale * scale * footprint * footprint;
    float core = exp2(-d2 / width2) * (radius * radius / width2);
    float power = OrbitHash(seed + 3u);
    power *= power;
    power *= power;
    float glow = 0.038 * exp2(-d2 * 125.0);
    float3 tint = lerp(float3(0.44, 0.69, 1.0), float3(1.0, 0.70, 0.39), OrbitHash(seed + 4u));
    return tint * (core + glow) * (0.09 + 3.8 * power * power) * (1.0 - smoothstep(0.029, 0.057, d2));
}

float3 DistantSky(float3 ray, float footprint)
{
    float3 p = ray * 5.0 + 7.31;
    float warp = NebulaNoise(p);
    p += 1.6 * warp;
    float dust = NebulaNoise(p * 2.2) + 0.55 * NebulaNoise(p * 4.76);
    float veil = dust + 0.27 * NebulaNoise(p * 10.5) + 0.14 * NebulaNoise(p * 22.8);
    float latitude = dot(ray, float3(-0.49, 0.86, 0.12)) + 0.28 * warp + 0.13 * veil;
    float band = exp2(-18.0 * latitude * latitude);
    float extinction = 1.0 - 0.87 * exp2(-63.0 * abs(latitude - 0.08 * dust));
    float3 gas = lerp(float3(0.008, 0.029, 0.063), float3(0.079, 0.024, 0.037), saturate(0.51 + 1.45 * warp));
    float3 sky = float3(0.003, 0.005, 0.011) + gas * exp2(3.6 * veil) * (0.10 + 0.73 * band) * extinction;
    float3 stars = StarShell(ray, 41.0, 0.040, footprint) + 0.53 * StarShell(ray, 106.0, 0.070, footprint);
    stars += 0.26 * StarShell(ray, 214.0, 0.102, footprint);
    return sky + stars * (0.47 + 0.76 * band) * extinction;
}

// u = 1/r and v = du/dphi in the ray's orbital plane. A fourth-order Runge-Kutta-
// Nystrom step for u'' = -u + 3u^2/2. With lensing off this traces a straight line.
void AdvanceOrbit(inout float u, inout float v, float h, float curvature)
{
    float a = u * (curvature * u - 1.0);
    float mid = u + 0.5 * h * v + 0.125 * h * h * a;
    float b = mid * (curvature * mid - 1.0);
    float endU = u + h * v + 0.5 * h * h * b;
    float c = endU * (curvature * endU - 1.0);
    u += h * v + (h * h / 6.0) * (a + 2.0 * b);
    v += (h / 6.0) * (a + 4.0 * b + c);
}

// Each intersection uses the same physical disk, even for rays that wrap around the hole.
// Alpha stores remaining transmittance for front-to-back integration.
void Accrete(inout float4 light, float u, float3 position, float angularMomentum, float weight, float minification)
{
    float r = rcp(u);
    float inner = smoothstep(2.18, 2.93, r);
    float outer = 1.0 - smoothstep(6.4, 11.94, r);
    float2 uv = float2(atan2(position.z, position.x) / (2.0 * OrbitPi), log2(0.5 * r) / LogDiskSpan);
    float4 field = DiskMap.SampleLevel(WrapSampler, uv, 0.0);
    float flux = lerp(field.x, field.y, minification);
    float heat = saturate(2.63 * u);
    // Circular orbital speed and gravitational redshift, with a softened receding limb.
    float doppler = sqrt(1.0 - 1.5 * u) / max(0.36, 1.0 - angularMomentum * u * sqrt(0.5 * u));
    float shift = 0.24 + 0.95 * doppler;
    float temperature = heat * shift + field.z * (1.0 - 0.66 * minification);
    float3 color = lerp(float3(1.0, 0.062, 0.011), float3(1.0, 0.44, 0.094), smoothstep(0.19, 1.06, temperature));
    color = lerp(color, float3(0.82, 0.93, 1.0), smoothstep(1.02, 1.80, temperature));
    float tau = (0.28 + 2.65 * field.w) * weight * inner * outer * saturate(4.7 * u);
    float alpha = 1.0 - exp2(-tau);
    float power = 2.75 * flux * heat * heat * shift * shift * shift;
    light.rgb += light.a * alpha * color * power;
    light.a *= 1.0 - alpha;
}

float3 Cosmos(float3 origin, float3 dir)
{
    float distanceRs = length(origin);
    if (distanceRs <= 1.0)
        return 0.0;

    bool lens = (Flags & 1u) == 0u;
    bool disk = (Flags & 2u) == 0u;
    float3 radial = origin / distanceRs;
    dir = normalize(dir);
    float cosine = dot(radial, dir);
    float3 transverse = dir - radial * cosine;
    float sine = length(transverse);
    float3 tangent = transverse / max(sine, 1.0e-7);
    float u = rcp(distanceRs);
    float impact = max(1.0e-5, distanceRs * sine * (lens ? rsqrt(max(1.0 - u, 1.0e-7)) : 1.0));
    float v = -cosine / impact;

    // The signed critical cone flips hemispheres at the photon sphere. Factoring
    // the cubic avoids cancellation around r = 1.5, including a view back out.
    float criticalCos = (1.5 * u - 1.0) * sqrt(1.0 + 3.0 * u);
    float criticalSin = 2.59807621 * u * sqrt(1.0 - u);
    float separation = length(float2(cosine - criticalCos, sine - criticalSin));
    float pixel = 0.94 / max(1.0, Resolution.y);
    float magnification = lens ? 1.0 + 0.58 / max(separation, pixel) : 1.0;

    // The disk is tilted about both axes. Disk-plane nodes are pi radians apart.
    // A thin scattering skin above and below the core softens the silhouette.
    float3 normal = normalize(float3(-0.115, 1.0, -0.045));
    float height = dot(normal, radial);
    float slope = dot(normal, tangent) * (height < 0.0 ? -1.0 : 1.0);
    float inclination = max(0.0001, length(float2(height, slope)));
    float node = atan2(max(abs(height), 1.0e-7), -slope);
    float skin = min(0.012, 0.45 * abs(height)) / inclination;
    float angularMomentum = impact * dot(normal, cross(radial, tangent));
    float4 light = float4(0.0, 0.0, 0.0, 1.0);
    float phi = 0.0;
    uint layer = 0u;
    float nextHit = disk ? node - skin : 20.0;
    float maxStep = min(0.20, 0.26 * impact);
    [loop]
    for (uint i = 0u; i < 68u; ++i)
    {
        float remaining = nextHit - phi;
        float h = min(maxStep, remaining);
        AdvanceOrbit(u, v, h, lens ? 1.5 : 0.0);
        phi += h;
        if (u <= 0.0 || u >= 1.0)
            break;

        if (remaining <= maxStep)
        {
            if (u > 1.0 / 12.0 && u < 1.0 / 2.18)
            {
                float3 position = radial * cos(phi) + tangent * sin(phi);
                float blur = smoothstep(0.004, 0.047, pixel * magnification) * smoothstep(1.2, 3.0, phi);
                Accrete(light, u, position, angularMomentum, layer == 1u ? 0.80 : 0.10, blur);
            }
            ++layer;
            if (layer == 3u)
            {
                node += OrbitPi;
                layer = 0u;
            }
            nextHit = node + (float(layer) - 1.0) * skin;
        }
    }

    if (u <= 0.0 && (Flags & 4u) == 0u)
    {
        // Back out the overshoot at infinity. The far field is nearly harmonic in phi.
        float escape = phi - atan2(-u, -v);
        float3 ray = lens ? radial * cos(escape) + tangent * sin(escape) : dir;
        float resolve = 1.0 - smoothstep(0.012, 0.069, pixel * magnification);
        light.rgb += light.a * lerp(float3(0.012, 0.014, 0.024), DistantSky(ray, pixel * magnification), resolve);
    }
    if (lens && disk)
    {
        // Unresolved higher-order images on the critical curve, behind the foreground disk.
        float width = 0.00074 + 0.52 * pixel;
        float d = separation / width;
        float core = exp2(-d * d) * (0.0012 / width);
        float corona = exp2(-96.0 * separation);
        float beam = saturate(0.5 + 0.18 * angularMomentum);
        float3 photon = lerp(float3(4.8, 1.05, 0.17), float3(16.0, 11.2, 5.54), beam);
        light.rgb += light.a * photon * (core + 0.024 * corona);
    }
    return light.rgb;
}

#endif
