#ifndef VerdantRadianceIncluded
#define VerdantRadianceIncluded

// Rebuild in world space each frame, including geometry outside the view frustum.
// One UAV barrier between dispatches. The two radiosity iterations read a complete
// previous solution, never neighbouring results from their own dispatch.
RWStructuredBuffer<uint> GIMaterial : register(u0);
RWStructuredBuffer<uint> GIPrimary : register(u1);
RWStructuredBuffer<uint> GISecondary : register(u2);
RWStructuredBuffer<uint> GITertiary : register(u3);
RWStructuredBuffer<float4> GIProbe : register(u4);
StructuredBuffer<float4> GIField : register(t3);
StructuredBuffer<uint> GIGlossField : register(t4);

static const int3 GIExtent = int3(128, 64, 128);
static const float GIMetres = 1.25;
static const uint GIBuried = 0xff000000u;

// Snap by whole probe strides. Keep the river floor in the grid up to the treetops.
float3 GIOrigin()
{
    return float3(2 * floor(Eye.x / (2 * GIMetres)) - 64, max(-4.0, 2 * floor(Eye.y / (2 * GIMetres)) - 52),
                  2 * floor(Eye.z / (2 * GIMetres)) - 64);
}

uint GIIndex(uint3 v)
{
    return v.x + 128 * (v.z + 128 * v.y);
}

uint GIProbeIndex(uint3 v)
{
    return 6 * (v.x + 64 * (v.z + 64 * v.y));
}

bool GIInside(int3 v)
{
    return all(v >= 0) && all(v < GIExtent);
}

// A8 (priority and projected coverage), octahedral normal, square-root RGB565.
// Integer maximum resolves coincident samples independently of dispatch order.
uint GISurface(float3 albedo, float3 n, float opacity)
{
    float2 oct = n.xz / max(.0001, dot(abs(n), 1.0));
    if (n.y < 0)
        oct = (1 - abs(oct.yx)) * (step(0, oct) * 2 - 1);
    uint2 uv = (uint2)round(saturate(.5 + .5 * oct) * 15);
    uint3 rgb = (uint3)round(sqrt(saturate(albedo)) * float3(31, 63, 31));
    return ((uint)round(255 * saturate(opacity)) << 24) | (uv.x << 20) | (uv.y << 16)
           | (rgb.r << 11) | (rgb.g << 5) | rgb.b;
}

float3 GINormal(uint m)
{
    float2 uv = float2((m >> 20) & 15, (m >> 16) & 15) * (2.0 / 15) - 1;
    float3 n = float3(uv.x, 1 - abs(uv.x) - abs(uv.y), uv.y);
    n.xz -= (step(0, uv) * 2 - 1) * saturate(-n.y);
    return normalize(n);
}

float3 GIAlbedo(uint m)
{
    float3 c = float3((m >> 11) & 31, (m >> 5) & 63, m & 31) / float3(31, 63, 31);
    return c * c;
}

float GICoverage(uint m)
{
    return (m >> 24) * (1.0 / 255);
}

// Every XZ column owns all 64 writes, including clearing last frame's vegetation.
// Expose the vertical faces of height discontinuities as well as the top surface.
[numthreads(8, 8, 1)]
void GITerrainCS(uint3 id : SV_DispatchThreadID)
{
    float3 origin = GIOrigin();
    float2 xz = (origin.xz + id.xy + .5) * GIMetres;
    float2 e = float2(GIMetres, 0);
    float h = Ground(xz);
    float4 sides = float4(Ground(xz - e), Ground(xz + e), Ground(xz - e.yx), Ground(xz + e.yx));
    float3 n = normalize(float3(sides.x - sides.y, 2 * GIMetres, sides.z - sides.w));
    float low = min(min(sides.x, sides.y), min(sides.z, sides.w));
    int top = (int)floor(h / GIMetres - origin.y);
    int shell = min(top, 1 + (int)floor(low / GIMetres - origin.y));
    float moss = smoothstep(.39, .76, Fbm(xz * .83) + .25 * n.y) * smoothstep(0, .6, h);
    float3 rock = lerp(float3(.158, .137, .093) * (1 - .41 * Wet), float3(.104, .225, .034), moss);
    uint stone = GISurface(rock, n, 1);

    float inland = xz.y - vfLip;
    float bend = 1.41 * sin(.24 * inland) + .72 * sin(.46 * inland);
    float channel = 2.17 + .58 * sin(.58 * inland + 1.32) + .83 * (Fbm(xz * .47) - .5);
    bool upper = inland >= 0 && abs(xz.x - bend) < channel;
    float level = upper ? vfDrop : 0;
    int pool = (int)floor(level / GIMetres - origin.y);
    uint water = 0;
    if (h < level)
    {
        float2 slope = vfWaves(xz, upper ? 100 : length(xz - float2(0, vfImpact)), GIMetres);
        water = GISurface(float3(.013, .125, .108), normalize(float3(slope.x, 1, slope.y)), .75);
    }

    [loop]
    for (int y = 0; y < GIExtent.y; ++y)
    {
        uint m = y < shell ? GIBuried : y <= top ? stone : 0u;
        if (water != 0 && y == pool)
            m = water;
        float height = (origin.y + y + .5) * GIMetres;
        [branch]
        if (abs(xz.x) < 4.1 && abs(inland + 2.2) < 3 && height > 0 && height < vfDrop && y > top)
        {
            float age = sqrt(max(0, (vfDrop - height) / 4.905));
            [unroll]
            for (int layer = 0; layer < 2; ++layer)
            {
                float speed = layer == 0 ? 2 : 1.41;
                if (abs(inland + speed * age) < .5 * GIMetres)
                {
                    float4 ribbon = vfRibbons(xz.x, age, layer, GIMetres);
                    float3 foam = saturate(ribbon.rgb / vfDaylight());
                    m = max(m, GISurface(foam, normalize(float3(0, speed, -9.81 * age)), ribbon.a));
                }
            }
        }
        GIMaterial[GIIndex(uint3(id.x, y, id.y))] = m;
    }
}

// Distribute thin geometry continuously over voxel centres as it bends in wind.
void GISplat(float3 p, float3 n, float3 albedo, float opacity)
{
    float3 q = p / GIMetres - GIOrigin() - .5;
    int3 base = (int3)floor(q);
    uint data = GISurface(albedo, n, 0);
    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        int3 corner = int3(i & 1, (i >> 1) & 1, i >> 2);
        int3 v = base + corner;
        float3 w = 1 - abs(frac(q) - corner);
        uint alpha = (uint)round(255 * opacity * saturate(1.6 * w.x * w.y * w.z));
        if (alpha != 0 && GIInside(v))
            InterlockedMax(GIMaterial[GIIndex(v)], data | (alpha << 24));
    }
}

float3 GILeaf(float pigment)
{
    return lerp(float3(.022, .153, .049), float3(.243, .492, .047), pigment * pigment) * (1 - .16 * Wet);
}

// The two halves of the dispatch also cover the hero and streamed understory.
// Sample frond centrelines from the same deformed vertex functions as the raster draws.
void GIFloorSample(uint index, bool streamed)
{
    uint endGrass = 9216 + 12288 + (streamed ? 4096 : 6144) * 8;
    if (index >= endGrass + 256)
        return;
    uint kind = index < 9216 ? 5 : index < 21504 ? 6 : index < endGrass ? 7 : 8;
    uint k = index - (kind == 5 ? 0 : kind == 6 ? 9216 : kind == 7 ? 21504 : endGrass);
    uint parts = kind == 5 ? 9 : kind == 8 ? 1 : 8;
    float seed, scale;
    float3 base = GroveFloorPlant(kind, k / parts, streamed, seed, scale);
    if (scale <= 0 || base.y < -.19)
        return;
    GroveVertex a = (GroveVertex)0;
    if (kind == 8)
    {
        GroveFlower(a, 0, base, seed, 8);
        GISplat(base + (a.world - base) * scale, a.normal, float3(.93, .063, .022), .12);
        return;
    }
    uint vertex = kind == 5 ? 37 : kind == 6 ? 18 : 6;
    GroveFrond(a, vertex, base, seed, k % parts, kind);
    if (kind != 5)
    {
        GroveVertex b = (GroveVertex)0;
        GroveFrond(b, vertex + 1, base, seed, k % parts, kind);
        a.world = .5 * (a.world + b.world);
    }
    GISplat(base + (a.world - base) * scale, a.normal, GILeaf(a.pigment.x),
            kind == 5 ? .52 : kind == 6 ? .31 : .08);
}

[numthreads(256, 1, 1)]
void GIForestCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    GIFloorSample((group.x % 656) * 256 + lane, group.x >= 656);
    bool palm = group.x < 736 ? group.x >= 640 : group.x >= 1248;
    GroveTree tree;
    [branch]
    if (group.x < 736)
        tree = GrovePlantTree(group.x, palm);
    else
        tree = GroveStreamTree(group.x - 736);
    if (tree.height <= 0)
        return;

    float3 bark = float3(.148, .091, .046) * (1 - .18 * Wet);
    if (lane < 32)
    {
        float t = lane / 31.0;
        float radius = tree.radius * (1 - t * (palm ? .38 : .91));
        GISplat(GroveSpine(tree, t), GroveDirection(tree.seed + t), bark, saturate(2 * radius / GIMetres));
    }
    else if (lane < 64)
    {
        if (!palm)
        {
            GroveLimb limb = GroveArm(tree, (lane - 32) / 4);
            float t = ((lane % 4) + 1) * .25;
            GISplat(GroveBough(limb, t), GroveUp, bark, saturate(2 * limb.radius * (1 - .93 * t) / GIMetres));
        }
    }
    else if (palm)
    {
        uint i = lane - 64;
        if (i < 60)
        {
            GroveVertex leaf = (GroveVertex)0;
            GroveFrond(leaf, 12 * (1 + i % 5) + 1, GroveSpine(tree, 1), tree.seed, i / 5, 4);
            GISplat(leaf.world, leaf.normal, GILeaf(leaf.pigment.x), .51);
        }
    }
    else
    {
        GroveVertex a = (GroveVertex)0, b = (GroveVertex)0;
        GroveSpray(a, 0, tree, lane - 64);
        GroveSpray(b, 5, tree, lane - 64);
        GISplat(.5 * (a.world + b.world), a.normal + b.normal, GILeaf(a.pigment.x), .66);
    }
}

// Keep coverage unchanged through every bounce. Square-root RGB8 resolves
// low-level colour bleed while allowing a linear intensity of 4 per channel.
uint GIStore(float3 light, uint material)
{
    uint3 rgb = (uint3)round(sqrt(saturate(light * .25)) * 255);
    return (material & 0xff000000u) | (rgb.r << 16) | (rgb.g << 8) | rgb.b;
}

float3 GILight(uint packed)
{
    float3 c = float3((packed >> 16) & 255, (packed >> 8) & 255, packed & 255) * (2.0 / 255);
    return c * c;
}

// Step exactly one cell on the dominant axis. One opacity contribution per
// crossed slab prevents a thin leaf from being counted more than once.
float3 GIStep(float3 d)
{
    return d / max(abs(d.x), max(abs(d.y), abs(d.z)));
}

float GISunVisibility(float3 p, float3 d, uint steps)
{
    float3 stride = GIStep(d);
    float visibility = 1;
    [loop]
    for (uint i = 0; i < steps; ++i)
    {
        p += stride;
        int3 cell = (int3)floor(p);
        if (!GIInside(cell))
            break;
        visibility *= 1 - GICoverage(GIMaterial[GIIndex(cell)]);
        if (visibility < .015)
            break;
    }
    return visibility;
}

[numthreads(4, 4, 4)]
void GIInjectCS(uint3 id : SV_DispatchThreadID)
{
    uint address = GIIndex(id);
    uint m = GIMaterial[address];
    if (m == 0 || m == GIBuried)
    {
        GIPrimary[address] = m;
        return;
    }
    float3 p = id + .5;
    float3 n = GINormal(m);
    bool thin = GICoverage(m) < .74;
    float direct = dot(n, Sun);
    direct = thin ? .23 + .77 * abs(direct) : saturate(direct);
    if (direct > 0)
        direct *= GISunVisibility(p, Sun, 42);

    // Hemisphere quadrature for the broad sky lobe. A leaf intercepts light
    // from both sides. Storm attenuation and lightning drive the source only.
    float sky = 0;
    [loop]
    for (uint j = 0; j < 4; ++j)
    {
        float3 d = normalize(float3((j & 1) ? .74 : -.74, 1, (j & 2) ? .74 : -.74));
        float facing = dot(n, d);
        float projected = thin ? .2 + .8 * abs(facing) : saturate(facing);
        sky += projected * GISunVisibility(p, d, 22) * (.25 / d.y);
    }
    float3 sunlight = float3(2.38, 1.95, 1.31) * (1 - .94 * Storm);
    float3 skylight = lerp(float3(.45, .62, .72), float3(.122, .205, .285), Storm)
                      + Flash * float3(.91, 1.26, 1.88);
    GIPrimary[address] = GIStore(GIAlbedo(m) * (direct * sunlight + sky * skylight), m);
}

// A miss contributes zero. The receiver already has its own direct sky and
// sun terms. Here we integrate only radiance scattered by other surfaces.
float3 GITrace(float3 p, float3 d, uint source, uint steps)
{
    float3 stride = GIStep(d);
    float3 radiance = 0;
    float visibility = 1;
    [loop]
    for (uint i = 0; i < steps; ++i)
    {
        p += stride;
        int3 v = (int3)floor(p);
        if (!GIInside(v))
            break;
        uint address = GIIndex(v);
        uint m;
        [branch]
        if (source == 0)
            m = GIPrimary[address];
        else
        {
            [branch]
            if (source == 1)
                m = GISecondary[address];
            else
                m = GITertiary[address];
        }
        float opacity = GICoverage(m);
        radiance += GILight(m) * (visibility * opacity);
        visibility *= 1 - opacity;
        if (visibility < .015)
            break;
    }
    return radiance;
}

// Icosahedral directions for radiosity. The probes use a denser dodecahedron.
// Fixed world directions keep equal-time captures identical across camera cuts.
float3 GIDirection(uint i, bool probe)
{
    float3 d = probe ? float3(0, .35682209, .93417236) : float3(0, .52573111, .85065081);
    d.y *= (i & 1) ? -1 : 1;
    d.z *= (i & 2) ? -1 : 1;
    if (i < 12)
        return i < 4 ? d : i < 8 ? d.yzx : d.zxy;
    return float3((i & 1) ? -1 : 1, (i & 2) ? -1 : 1, (i & 4) ? -1 : 1) * .57735027;
}

[numthreads(4, 4, 4)]
void GIBounceCS(uint3 id : SV_DispatchThreadID)
{
    uint address = GIIndex(id);
    uint m = GIMaterial[address];
    uint result = m;
    [branch]
    if (m != 0 && m != GIBuried)
    {
        float3 n = GINormal(m);
        float3 sum = 0;
        float weight = 0;
        [loop]
        for (uint i = 0; i < 12; ++i)
        {
            float3 d = GIDirection(i, false);
            float cosine = dot(n, d);
            float w = GICoverage(m) < .74 ? abs(cosine) : saturate(cosine);
            if (w > 0)
                sum += GITrace(id + .5, d, Iteration, 14) * w;
            weight += w;
        }
        // L(k+1) = Ldirect + albedo * integral(L(k) * cos(theta) / pi).
        // Reusing Ldirect here prevents duplicate accumulation of early paths.
        float3 primary = GILight(GIPrimary[address]);
        result = GIStore(primary + GIAlbedo(m) * sum / max(.001, weight), m);
    }
    [branch]
    if (Iteration == 0)
        GISecondary[address] = result;
    else
        GITertiary[address] = result;
}

[numthreads(4, 4, 4)]
void GIProbeCS(uint3 id : SV_DispatchThreadID)
{
    uint3 centre = 2 * id + 1;
    uint first = GIProbeIndex(id);
    float confidence = saturate(2 * (1 - GICoverage(GIMaterial[GIIndex(centre)])));
    float3 px = 0, nx = 0, py = 0, ny = 0, pz = 0, nz = 0;
    [branch]
    if (confidence > 0)
    {
        [loop]
        for (uint i = 0; i < 20; ++i)
        {
            float3 d = GIDirection(i, true);
            float3 light = GITrace(centre + .5, d, GIMode == 1 ? 0u : 2u, 20);
            px += light * saturate(d.x);
            nx += light * saturate(-d.x);
            py += light * saturate(d.y);
            ny += light * saturate(-d.y);
            pz += light * saturate(d.z);
            nz += light * saturate(-d.z);
        }
    }
    // All six cosine lobes have the same sum by symmetry.
    float scale = confidence / (2 * (.35682209 + .93417236) + 4 * .57735027);
    GIProbe[first] = float4(px * scale, confidence);
    GIProbe[first + 1] = float4(nx * scale, confidence);
    GIProbe[first + 2] = float4(py * scale, confidence);
    GIProbe[first + 3] = float4(ny * scale, confidence);
    GIProbe[first + 4] = float4(pz * scale, confidence);
    GIProbe[first + 5] = float4(nz * scale, confidence);
}

// Glossy lobes retain a short reflection ray through the same final radiance
// volume. Broad lobes use the angularly filtered probes to suppress aliasing.
float3 GIGlossRay(float3 p, float3 direction)
{
    float3 stride = GIStep(direction);
    float3 light = 0;
    float visibility = 1;
    [loop]
    for (uint i = 0; i < 16; ++i)
    {
        p += stride;
        int3 v = (int3)floor(p);
        if (!GIInside(v))
            break;
        uint m = GIGlossField[GIIndex(v)];
        float opacity = GICoverage(m);
        light += GILight(m) * (visibility * opacity);
        visibility *= 1 - opacity;
        if (visibility < .015)
            break;
    }
    return light;
}

float3 Indirect(float3 p, float3 n, float3 view, float3 albedo, float roughness)
{
    [branch]
    if (GIMode == 0)
        return 0;

    if (dot(n, view) < 0)
        n = -n;
    float3 v = p / GIMetres - GIOrigin();
    float3 margin = min(v, GIExtent - v);
    float fade = smoothstep(0, 5, min(margin.x, margin.z)) * saturate(margin.y * .5);
    if (fade <= 0)
        return 0;
    float3 r = reflect(-view, n);
    float3 q = (v + .66 * n - 1.5) * .5;
    int3 base = (int3)floor(q);
    float3 diffuse = 0, specular = 0;
    float confidence = 0;
    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        int3 corner = int3(i & 1, (i >> 1) & 1, i >> 2);
        int3 neighbour = base + corner;
        float3 t = 1 - abs(frac(q) - corner);
        float3 delta = neighbour * 2 + 1.5 - v;
        float w = t.x * t.y * t.z * saturate(.55 + .45 * dot(delta, n));
        uint first = GIProbeIndex(clamp(neighbour, 0, GIExtent / 2 - 1));
        float4 x = GIField[first + (n.x < 0 ? 1 : 0)];
        float3 y = GIField[first + (n.y < 0 ? 3 : 2)].rgb;
        float3 z = GIField[first + (n.z < 0 ? 5 : 4)].rgb;
        diffuse += w * (x.rgb * (n.x * n.x) + y * (n.y * n.y) + z * (n.z * n.z));
        confidence += w * x.a;
        float3 rx = GIField[first + (r.x < 0 ? 1 : 0)].rgb;
        float3 ry = GIField[first + (r.y < 0 ? 3 : 2)].rgb;
        float3 rz = GIField[first + (r.z < 0 ? 5 : 4)].rgb;
        specular += w * (rx * (r.x * r.x) + ry * (r.y * r.y) + rz * (r.z * r.z));
    }
    diffuse /= max(.06, confidence);
    specular /= max(.06, confidence);
    float gloss = 1 - smoothstep(.03, .4, roughness);
    [branch]
    if (gloss > 0)
        specular = lerp(specular, GIGlossRay(v + .55 * n, r), gloss * .78);
    float fresnel = .038 + (.962 - .92 * roughness) * pow(1 - saturate(dot(n, view)), 5);
    specular = lerp(specular, diffuse, roughness * roughness);
    return fade * (albedo * diffuse * (1 - fresnel) + fresnel * specular * (1 - .52 * roughness));
}

#endif
