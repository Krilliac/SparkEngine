// Sanctuary. World distances and the projected ray footprint are in metres.
// Albedo is linear diffuse reflectance (F0 for conductors). Roughness is perceptual.
#ifndef SANCTUARY_FINISHES_HLSLI
#define SANCTUARY_FINISHES_HLSLI

struct Surface
{
    float3 albedo;
    float3 n;
    float rough;
    float metal;
    float transmission;
    float3 emission;
};

float FxHash(float2 p)
{
    uint2 k = asuint(p + float2(37.25, 81.75));
    uint h = k.x * 0x9e3779b9u ^ k.y * 0x85ebca6bu;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    return (h >> 8) * (1.0 / 16777216.0);
}

// One lattice evaluation supplies both the value and its analytic gradient.
// The gradient is local to this octave, so relief strengths are slopes.
float3 FxField(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    float2 t = f * f * (3 - 2 * f);
    float a = FxHash(cell);
    float b = FxHash(cell + float2(1, 0));
    float c = FxHash(cell + float2(0, 1));
    float d = FxHash(cell + 1);
    float lo = lerp(a, b, t.x);
    float hi = lerp(c, d, t.x);
    return float3(lerp(lo, hi, t.y), 6 * f * (1 - f) * float2(lerp(b - a, d - c, t.y), hi - lo));
}

float FxNoise(float2 p)
{
    return FxField(p).x;
}

float FxVisibility(float cellsPerPixel)
{
    return 1 - smoothstep(.18, .55, cellsPerPixel);
}

float3 FxDetail(float2 p, float cellsPerPixel)
{
    [branch] if (cellsPerPixel >= .55)
        return 0;
    return (FxField(p) - float3(.5, 0, 0)) * FxVisibility(cellsPerPixel);
}

// Box coverage of a narrow seam, including when both its edges lie inside one pixel.
float FxSeam(float distance, float radius, float width)
{
    return saturate(min(2 * radius, radius + .5 * width - abs(distance)) / width);
}

void FxMarble(float3 p, float w, inout Surface s)
{
    // Slice one vein field through the whole block so the veins turn over the edge of the slab.
    float2 q = float2(dot(p, float3(.86, .37, .5)), dot(p, float3(-.5, -.83, .86)));
    float cloud = FxNoise(q * 1.69 + 7.3) - .5;
    float fold = FxNoise(q * float2(2.2, 4.1)) - .5;
    float vein = FxNoise(q * float2(.62, 1.24) + float2(.46 * fold, .52 * cloud)) - .5;
    vein += .21 * fold + .077 * FxDetail(q * 12.7, w * 13).x + .023 * FxDetail(q * 46, w * 46).x;
    float dust = FxDetail(q * 172, w * 172).x;
    vein += .008 * dust;

    // Smoky calcite either side of a variable-width graphite core. A thinner
    // iron-rich strand splits away and rejoins it as the fold changes sign.
    float halo = 1 - smoothstep(.003, .093, abs(vein));
    float core = FxSeam(vein, .005 + .004 * cloud, .004 + 2.2 * w);
    float iron = FxSeam(vein + .29 * fold * fold - .007, .0027, .002 + 2.6 * w);
    s.albedo = float3(.78, .747, .68) * (1 + .12 * cloud + .07 * fold + .065 * dust);
    s.albedo = lerp(s.albedo, float3(.26, .286, .303), .62 * halo + .36 * core);
    s.albedo = lerp(s.albedo, float3(.38, .215, .091), .69 * iron);
    s.rough = .157 + .052 * halo + .024 * cloud + .016 * dust;
}

void FxWood(float2 uv, bool walnut, float w, inout Surface s, out float2 slope)
{
    // u follows the saw cut. Bend both the growth bands and the open pores
    // with the same slow change in direction. Oak has prominent medullary rays.
    float sweep = FxNoise(uv * float2(1.48, 5.8)) - .5;
    float curl = FxNoise(uv * float2(4.6, 18.3) + 8.1) - .5;
    uv.y += (walnut ? .068 : .027) * sweep + .006 * curl;
    float band = FxDetail(uv * float2(2.6, 39), w * 39).x;
    float3 ring = FxDetail(uv * float2(3.8, 119), w * 119);
    float3 pores = FxDetail(uv * float2(64, 580), w * 580);
    float ray = smoothstep(.19, .43, FxDetail(uv * float2(270, 68), w * 270).x);
    float3 base = walnut ? float3(.183, .072, .031) : float3(.493, .298, .145);
    float shade = .28 * sweep + .22 * curl + .38 * band + .37 * ring.x + .36 * pores.x;
    s.albedo = base * (1 + shade * float3(.82, 1, 1.17) + (walnut ? .04 : .24) * ray);
    s.rough = (walnut ? .28 : .36) - .072 * ring.x - .13 * pores.x;
    slope = (ring.yz * .038 + pores.yz * .079) * float2(.12, 1);
}

// Distance to the nearest leather grain boundary and direction away from it.
// Only resolved close-ups pay for the nine neighbouring cells.
float3 FxGrainBoundary(float2 p)
{
    float3 nearA = float3(12, 0, 0);
    float3 nearB = nearA;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y);
            float seed = FxHash(floor(p) + offset);
            float2 site = offset + .19 + .62 * float2(seed, frac(seed * 4096)) - frac(p);
            float3 entry = float3(dot(site, site), site);
            nearB = entry.x < nearA.x ? nearA : (entry.x < nearB.x ? entry : nearB);
            nearA = entry.x < nearA.x ? entry : nearA;
        }
    }
    float2 direction = nearA.yz - nearB.yz;
    return float3(.5 * (nearB.x - nearA.x), direction) * rsqrt(dot(direction, direction));
}

void FxLeather(float2 uv, float w, inout Surface s, out float2 slope)
{
    float wear = FxNoise(uv * 3.53) - .5;
    float3 flex = FxField(uv * float2(9, 23) + wear * .54);
    float valley = flex.x - .53;
    float crease = FxSeam(valley, .026, .05 + 25 * w) * smoothstep(-.23, .16, wear);
    float3 hide = FxDetail(uv * 77.3, w * 78);
    slope = hide.yz * .04 + flex.yz * (.012 + .086 * crease * sign(valley));
    float grain = 0;
    [branch] if (w * 327 < .55)
    {
        float3 cell = FxGrainBoundary(uv * float2(289, 327) + .17 * hide.x);
        grain = FxSeam(cell.x, .053, .066 + w * 327) * FxVisibility(w * 327);
        slope += .183 * cell.yz * grain;
    }
    s.albedo = float3(.355, .106, .036) * (1 + .27 * wear + .16 * hide.x - .27 * crease - .18 * grain);
    s.rough = .399 - .132 * wear + .125 * grain + .073 * crease - .047 * hide.x;
}

void FxTextile(uint id, float2 uv, float w, inout Surface s, out float2 slope)
{
    // Modulate the yarn thickness over centimetres. The open weave transmits
    // through its interstices and converges to its mean coverage at distance.
    bool sheer = id == 9;
    bool rug = id == 14;
    float density = rug ? 177 : (sheer ? 647 : 812);
    float3 slub = FxDetail(uv * float2(53, 7), w * 53);
    float2 threads = uv * density + float2(.13, .07) * slub.x;
    float visibility = FxVisibility(w * density);
    float2 phase = 6.2831853 * threads;
    float2 yarn = cos(phase) * visibility;
    float weave = .5 * (yarn.x + yarn.y);
    float3 fiber = FxDetail(uv * (density * 1.41), w * density * 1.41);
    slope = .039 * slub.yz + (rug ? .208 : .097) * (sin(phase) * visibility + fiber.yz);
    s.albedo = (rug ? float3(.582, .43, .279) : float3(.824, .777, .676))
               * (1 + .127 * slub.x + .082 * weave + .121 * fiber.x);
    s.rough = rug ? .918 : .818;
    if (sheer)
        s.transmission = .55 - .273 * weave + .081 * yarn.x * yarn.y - .137 * slub.x;
}

// Signed distances to the closest joint on each axis. The flanks perturb
// the highlight on either side of the recess even on polished marble.
float FxJoints(float2 uv, float2 size, float radius, float w, out float2 bevel)
{
    float2 d = (frac(uv / size + .5) - .5) * size;
    float width = w + .42 * radius;
    float2 gap = float2(FxSeam(d.x, radius, width), FxSeam(d.y, radius, width));
    float2 rim = float2(FxSeam(d.x, 2 * radius, width), FxSeam(d.y, 2 * radius, width));
    bevel = sign(d) * (rim - gap);
    return gap.x + gap.y - gap.x * gap.y;
}

void FxPaving(float2 uv, float w, inout Surface s, out float2 slope)
{
    // Stagger tumbled limestone flags by half a course. Give each flag its
    // own bed of sediment and elongated voids, with rougher exposed interiors.
    float2 size = float2(.9, .6);
    uv.x += size.x * frac(.5 * floor(uv.y / size.y));
    float2 bevel;
    float grout = FxJoints(uv, size, .0023, w, bevel);
    float block = FxHash(floor(uv / size)) - .5;
    float2 q = uv + block * float2(1.78, 3.67);
    float bed = FxNoise(q * float2(3, 8)) - .5;
    q.y += .027 * bed;
    float3 layers = FxDetail(q * float2(11, 63), w * 63);
    float3 pits = FxDetail(q * float2(124, 251), w * 251);
    float open = smoothstep(.178, .425, pits.x + .27 * layers.x);
    float shade = .143 * block + .169 * bed + .11 * layers.x - .342 * open;
    s.albedo = lerp(float3(.626, .543, .421) * (1 + shade), float3(.217, .191, .157), grout);
    s.rough = .579 + .119 * layers.x + .132 * open + .119 * grout;
    slope = .209 * bevel + .063 * layers.yz - (.053 + .233 * open) * pits.yz;
}

void FxMosaic(float2 uv, float w, inout Surface s, out float2 slope)
{
    // Hand-set vitreous tesserae. Fade the random tile normals before the
    // grid becomes subpixel, preserving the average area of the pale grout.
    float2 size = float2(.05, .05);
    float2 cell = floor(uv / size);
    float2 bevel;
    float clarity = FxVisibility(w / size.x);
    float grout = lerp(.0784, FxJoints(uv, size, .001, w, bevel), clarity);
    float2 tilt = (float2(FxHash(cell), FxHash(cell + 319)) - .5) * clarity;
    float3 glaze = FxDetail(uv * 86, w * 86);
    float3 tile = lerp(float3(.013, .129, .165), float3(.067, .418, .419), .5 + tilt.x);
    s.albedo = lerp(tile * (1 + .186 * glaze.x), float3(.47, .535, .512), grout);
    s.rough = lerp(.143 + .073 * tilt.y, .712, grout);
    slope = tilt * .061 + .139 * bevel * clarity + .019 * glaze.yz;
}

Surface Finish(uint id, float3 p, float3 n, float3 tint, float footprint)
{
    Surface s;
    s.albedo = 1;
    s.n = n;
    s.rough = .47;
    s.metal = 0;
    s.transmission = 0;
    s.emission = 0;

    float w = max(footprint, .00002);
    float3 face = abs(n);
    bool horizontal = face.y >= max(face.x, face.z);
    float3 u = !horizontal && face.x > face.z ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 v = horizontal ? float3(0, 0, 1) : float3(0, 1, 0);
    float2 uv = float2(dot(p, u), dot(p, v));
    float2 slope = 0;

    [branch] if (id == 0) // Lime plaster
    {
        float lime = FxNoise(uv * 1.73) - .5;
        float3 trowel = FxDetail(uv * float2(8, 21) + lime, w * 21);
        float3 sand = FxDetail(uv * 376, w * 376);
        s.albedo = float3(.776, .717, .613) * (1 + .057 * lime + .044 * trowel.x + .093 * sand.x);
        slope = .022 * trowel.yz + .104 * sand.yz;
        s.rough = .784 + .088 * trowel.x;
    }
    else if (id == 1)
    {
        FxMarble(p, w, s);
        if (horizontal && abs(p.y) < .004)
        {
            float2 bevel;
            float joint = FxJoints(uv, float2(2, 1), .0011, w, bevel);
            s.albedo = lerp(s.albedo, float3(.363, .32, .291), joint);
            s.rough = lerp(s.rough, .643, joint);
            slope = .069 * bevel;
        }
    }
    else if (id == 2 || id == 3)
    {
        FxWood(horizontal ? uv : uv.yx, id == 3, w, s, slope);
        if (!horizontal)
            slope = slope.yx;
    }
    else if (id == 4)
        FxLeather(uv, w, s, slope);
    else if (id == 5 || id == 6) // Brushed brass and stainless steel
    {
        float3 strokes = FxDetail(uv * float2(5.8, 98), w * 98);
        float3 scuff = FxDetail(uv * float2(17, 835), w * 835);
        float brushing = .031 * strokes.x + .116 * scuff.x;
        s.albedo = (id == 5 ? float3(.878, .581, .231) : float3(.558, .578, .607)) * (1 + brushing);
        s.rough = (id == 5 ? .227 : .286) - brushing;
        s.metal = 1;
        slope = float2(.08, 1) * (.039 * strokes.yz + .123 * scuff.yz);
    }
    else if (id == 7) // Satin blackened metal
    {
        s.albedo = float3(.034, .031, .027);
        s.metal = .68;
        s.rough = .311;
    }
    else if (id == 8 || id == 19) // Single glazing and smoked appliance fronts
    {
        s.albedo = id == 8 ? float3(.91, .967, .959) : float3(.044, .055, .061);
        s.rough = id == 8 ? .032 : .073;
        s.transmission = id == 8 ? .94 : .30;
    }
    else if (id == 9 || id == 11 || id == 14)
        FxTextile(id, uv, w, s, slope);
    else if (id == 10)
    {
        s.albedo = float3(.83, .677, .428);
        s.emission = float3(6, 3.72, 1.86) * tint;
        s.rough = .346;
    }
    else if (id == 12)
        FxPaving(uv, w, s, slope);
    else if (id == 13) // Silvery olive foliage
    {
        float dapple = FxDetail(uv * 27, w * 27).x;
        s.albedo = lerp(float3(.091, .153, .031), float3(.252, .304, .135), saturate(.31 - .5 * n.y));
        s.albedo *= 1 + .26 * dapple;
        s.rough = .484 + .07 * dapple;
    }
    else if (id == 15)
        FxMosaic(uv, w, s, slope);
    else if (id == 17) // Glazed porcelain
    {
        s.albedo = float3(.836, .823, .772);
        s.rough = .113;
    }
    else if (id == 18)
    {
        s.albedo = float3(.961, .949, .916);
        s.metal = 1;
        s.rough = .024;
    }

    // Artwork (16) uses the supplied linear pigment directly.
    s.albedo = saturate(s.albedo * tint);
    float3 relief = u * slope.x + v * slope.y;
    s.n = normalize(n - (relief - n * dot(n, relief)));
    return s;
}

#endif
