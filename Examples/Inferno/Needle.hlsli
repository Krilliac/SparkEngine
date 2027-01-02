// Grove::FuelTint stores a UNORM8 stage in the low 3:2:3 bits of RGB.
// The high byte still controls incandescence, growth and needle cutouts.
float FuelProgress(uint3 tint, float2 bary)
{
    uint3 stage = ((tint >> 11) & 224u) | ((tint >> 5) & 24u) | (tint & 7u);
    return dot(float3(stage), float3(1 - bary.x - bary.y, bary)) / 255.;
}

// Value noise in the attached triangle frame. Neither the observer nor time
// affects the cracks. Motion and subsequent rain probes find the same holes.
float FlakeNoise(float2 p, float seed)
{
    float2 cell = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    float a = lerp(Hash(float3(cell, seed)), Hash(float3(cell + float2(1,0), seed)), f.x);
    float b = lerp(Hash(float3(cell + float2(0,1), seed)), Hash(float3(cell + 1, seed)), f.x);
    return lerp(a, b, f.y);
}

float FuelGrain(float2 bary, uint primitive)
{
    float2 key = float2(primitive & 1023u, primitive >> 10);
    float2 axis = float2(2 * bary.x + bary.y - 1, bary.y);
    float2 p = axis * float2(3.4, 6.8) + key;
    float broad = FlakeNoise(p, 39);
    float fine = FlakeNoise(float2(p.x + .38 * p.y, p.y - .38 * p.x) * 3.1, 17);
    return .68 * broad + .32 * fine;
}

float FlakeThreshold(float grain)
{
    return .79 + .19 * smoothstep(.17, .83, grain);
}

bool KeepFuel(float2 bary, uint primitive)
{
    uint index = primitive * 3;
    uint3 tint = uint3(Mesh[index].tint, Mesh[index + 1].tint, Mesh[index + 2].tint);
    float stage = FuelProgress(tint, bary);
    if (stage < .79)
        return true;
    // The basal rib remains as a thread of charcoal on woody sprays.
    if (bary.y < .055 && (tint.x & 0x80000000u) && Mesh[index].material == 20)
        return true;
    if (stage >= .98)
        return false;
    return stage < FlakeThreshold(FuelGrain(bary, primitive));
}

// index is the first vertex, whereas KeepFuel receives a primitive ID.
// The exposed edge of each flake follows the exact same contour as the holes.
float3 FuelSurface(Vertex a, Vertex b, Vertex c, float2 f, uint index, float3 base, out float ember)
{
    uint3 tint = uint3(a.tint, b.tint, c.tint);
    float stage = FuelProgress(tint, f);
    ember = 0;
    if (stage <= 0)
        return base;

    float grain = FuelGrain(f, index / 3u);
    float variation = grain - .5;
    float dry = smoothstep(.015, .19, stage - .1 * variation);
    float carbon = smoothstep(.28, .49, stage - .09 * variation);
    float3 dryLeaf = lerp(float3(.18,.058,.012), float3(.53,.28,.064), grain);
    float3 charcoal = float3(.012,.009,.008) * (.32 + 1.5 * grain);
    base = lerp(lerp(base, dryLeaf, dry), charcoal, carbon);

    float3 glow = a.material == 11 ? float3(tint >> 24) / 255. : float3((tint >> 28) & 7u) / 7.;
    float front = stage - .21 * variation;
    float edge = smoothstep(.17, .29, front) * (1 - smoothstep(.35, .51, front));
    float heat = dot(glow, float3(1 - f.x - f.y, f));
    ember = saturate(heat * (1.38 * edge + .08)) * (1 - smoothstep(.49, .54, stage));

    // Powdery sheets turn pale before they detach. Small cracks expose the
    // black layer underneath, including on the remnant basal rib.
    float margin = FlakeThreshold(grain) - stage;
    float crust = smoothstep(.60, .74, stage - .16 * variation);
    float rim = 1 - smoothstep(0, .027, abs(margin));
    float fissure = smoothstep(.012, .065, abs(grain - .47));
    float ash = saturate(crust * (.14 + .68 * fissure) + .72 * rim) * step(0, margin);
    return lerp(base, float3(.48,.44,.39) * (.45 + grain), ash);
}

// Forest.h emits each spray with its attached edge AB and its free tip C.
// Keep the cutout in the moving triangle's frame, even when the crown falls.
bool KeepNeedle(float2 bary, uint primitive, float distanceToHit)
{
    float t = bary.y;
    float side = 2 * bary.x + t - 1;
    float spread = abs(side);
    float edge = spread / max(1 - t, .00001);
    if (t < .035 || edge < .36)
        return true;

    Vertex root = Mesh[primitive * 3];
    if (root.tint & 0x80000000u)
        return true;

    // Stagger the shoots on either side of the central stem. Their axes
    // sweep towards C. Taper each one independently towards the silhouette.
    float2 key = float2(primitive & 1023u, primitive >> 10);
    float seed = Hash(float3(key, side < 0 ? 17 : 43));
    float along = t - spread * (.25 + .19 * seed + .13 * spread);
    float shoot = along * (6 + 4 * seed) + 23 * seed;
    float lengthSeed = Hash(float3(key, floor(shoot)));
    float taper = 1 - abs(2 * frac(shoot) - 1);
    float reach = .414 + (.365 + .24 * lengthSeed) * taper;

    // A shadow ray's distanceToHit starts at the receiver. Use distance
    // from the eye to the same anchor for all queries, so the holes agree.
    // Rain probes pass a negative distance to keep contacts independent of the camera.
    float farFade = distanceToHit < 0 ? 0 : smoothstep(13, 42, length(root.p - Eye));
    float barb = (along - .18 * spread) * (31 + 12 * seed) + 5 * seed;
    float fringe = 1 - abs(2 * frac(barb) - 1);
    reach += lerp(.17 * fringe, .085, farFade);
    reach = lerp(reach, .75, .52 * farFade);
    return edge * smoothstep(.035, .115, t) <= reach;
}

float3 NeedleRGB(uint tint)
{
    // Reconstruct the centre of each RGB565 bin without leaking stage bits.
    tint = (tint & 0x00f8fcf8u) | 0x00040204u;
    return float3((tint >> 16) & 255, (tint >> 8) & 255, tint & 255) / 255.;
}

// Interpolate the actual growth at the vertices, including the attachment
// points on neighboring shoots. A local barycentric gradient resets at AB.
float3 NeedleTint(Vertex a, Vertex b, Vertex c, float2 bary)
{
    float3 w = float3(1 - bary.x - bary.y, bary);
    float3 rgb = NeedleRGB(a.tint) * w.x + NeedleRGB(b.tint) * w.y + NeedleRGB(c.tint) * w.z;
    uint3 growth = (uint3(a.tint, b.tint, c.tint) >> 24) & 15u;
    float tip = dot(float3(growth), w) / 15.;
    return pow(rgb, 2.2) * lerp(float3(.61,.74,.69), float3(1.54,1.38,.82), tip);
}
