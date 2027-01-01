#ifndef VerdantGroveIncluded
#define VerdantGroveIncluded

// Each draw regenerates the same rooted plants. No frame-dependent seeds or camera-facing geometry.
// Pass        Trunks   Limbs   Vines   Crown   Palms   Banana   Ferns   Grass   Heliconia
// Vertices       576     108     240       6      72       72      36      12          18
// Instances      736    8320    1280  122880    1152     9216   12288   49152        4096
// Passes 10..18 render the rolling forest. Passes 20 and 21 replace crown draws 3 and 13
// with fourteen separately instanced, independently deforming leaf blades per twig.
uint GroveKind()
{
    return Pass == 20 || Pass == 21 ? 3u : Pass % 10u;
}

struct GroveVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    nointerpolation float2 pigment : TEXCOORD3;
    nointerpolation float coverage : TEXCOORD4;
};

static const float3 GroveUp = float3(0, 1, 0);
static const float GroveTau = 6.2831853;

float3 GroveDirection(float angle)
{
    return float3(cos(angle), 0, sin(angle));
}

// Two triangles per grid cell. Coordinates increase along the axis of growth.
float2 GroveCell(uint v, uint columns, uint rows)
{
    uint quad = v / 6;
    uint id = v % 6;
    float2 corner = float2(id == 1 || id == 4 || id == 5, id == 2 || id == 3 || id == 5);
    return (float2(quad % columns, quad / columns) + corner) / float2(columns, rows);
}

float3 GroveWind(float3 p, float offset)
{
    float phase = dot(p.xz, float2(.36, .19)) - Time * 1.92;
    float gust = sin(phase) + .43 * sin(phase * 2.36 - p.y * .8 + offset);
    return WindStrength * (.26 + Storm) * float3(.56 + gust, .18 * sin(Time * 3 + offset), .45 * cos(phase * .8));
}

bool GroveCulled(float3 center, float radius)
{
    float3 q = center - Eye;
    float depth = dot(q, Forward);
    float2 span = TanHalf * float2(Aspect, 1);
    return depth < -radius ||
           any(abs(float2(dot(q, Right), dot(q, Up))) > depth * span + radius * sqrt(1 + span * span));
}

struct GroveTree
{
    float3 root;
    float3 lean;
    float height;
    float radius;
    float seed;
};

GroveTree GroveSeedling(float2 xz, float seed, bool palm, float side, float scale)
{
    float vigor = Hash(seed + 2);
    GroveTree tree;
    tree.root = float3(xz.x, Ground(xz) - .55, xz.y);
    tree.seed = seed;
    tree.height = (palm ? 4.4 + 7 * vigor : 8.8 + 14 * vigor + 4 * Hash(seed + 3)) * scale;
    tree.radius = (palm ? .115 : .28) * (1 + vigor * 1.15) * (.83 + .46 * Hash(seed + 4)) * scale;
    tree.lean = GroveDirection(GroveTau * Hash(seed + 5)) * (.4 + Hash(seed + 6) * 1.55);
    if (palm)
        tree.lean.x -= side * .8;
    return tree;
}

GroveTree GrovePlantTree(uint id, bool palm)
{
    // Jittered strata keep the sky broken across the whole flyover, with denser spacing by water.
    uint columns = palm ? 3 : 10;
    float seed = (float)id * 13 + 41;
    // Palm batches start after the hardwoods but occupy their own local strata.
    if (palm)
        id -= 640u;
    float side = (id & 1) ? 1 : -1;
    float z = ((id / (2 * columns)) + Hash(seed)) * (palm ? 6.5 : 4.0625) - (palm ? 28 : 40);
    float band = ((id / 2) % columns + Hash(seed + 1)) / columns;
    float edge = (palm ? .72 : 1.16) + band * (palm ? 11 : 45 + band * 23);
    float x = Bank(z) + side * (WidthAt(z) + edge);
    return GroveSeedling(float2(x, z), seed, palm, side, 1);
}

// Shared with the radiance pass. Filtering is by world position, never by camera orientation.
// The nearest possible departing tile starts 3.5 * 20 m away. Fade before that boundary.
GroveTree GroveStreamTree(uint id)
{
    float4 p = Plants[id];
    float distanceXZ = length(p.xy - Eye.xz);
    if (p.w == 0 || distanceXZ >= 70)
        return (GroveTree)0;
    float across = p.x - Bank(p.y);
    if (abs(across) < WidthAt(p.y) + .85)
        return (GroveTree)0;
    return GroveSeedling(p.xy, p.z, id >= 512, sign(across), p.w);
}

// Bases and scales are used identically by rasterization and indirect lighting.
float3 GroveFloorPlant(uint kind, uint id, bool streamed, out float seed, out float scale)
{
    float2 xz;
    if (streamed)
    {
        uint first = kind == 5 ? 576 : kind == 6 ? 1600 : kind == 7 ? 3136 : 7232;
        float4 p = Plants[first + id];
        xz = p.xy;
        seed = p.z;
        // Ground cover uses a 4x4 window instead of 8x8, so its guaranteed radius is 30 m.
        scale = p.w * (1 - smoothstep(23, 30, length(xz - Eye.xz)));
        if (scale == 0 || abs(xz.x - Bank(xz.y)) < WidthAt(xz.y) + .24)
        {
            scale = 0;
            return 0;
        }
    }
    else
    {
        seed = id * 7.0 + kind * 3151.0;
        float side = (id & 1) ? 1 : -1;
        float z = -32 + 98 * Hash(seed);
        float band = Hash(seed + 1);
        float spread = kind == 5 ? 24 : kind == 6 ? 12 : kind == 7 ? 6 : 4;
        float edge = (kind == 5 ? .87 : .24) + spread * band * band;
        xz = float2(Bank(z) + side * (WidthAt(z) + edge), z);
        scale = 1;
    }
    float y = Ground(xz) - .064;
    if (y < -.19)
        scale = 0;
    return float3(xz.x, y, xz.y);
}

float3 GroveSpine(GroveTree tree, float t)
{
    float3 turn = cross(tree.lean, GroveUp) * (.14 * sin(t * 6 + tree.seed) * t);
    return tree.root + GroveUp * (t * tree.height) + tree.lean * (t * t) + turn
           + GroveWind(tree.root, tree.seed) * (.16 * t * t);
}

struct GroveLimb
{
    float3 anchor;
    float3 run;
    float rise;
    float bend;
    float radius;
};

GroveLimb GroveArm(GroveTree tree, uint arm)
{
    bool root = arm >= 8;
    float seed = tree.seed + arm * 137;
    float angle = tree.seed + arm * 2.39996 + Hash(seed + 17) * .56;
    // Start broken tiers of spreading boughs on successive trunk rings.
    float t = root ? .125 : (4 + (arm + 1) / 2) * .125;
    float reach = root ? tree.radius * 3.8 : tree.height * (.17 + .145 * Hash(seed + 13));
    float rise = tree.height * (.19 + .12 * Hash(seed + 16) - .016 * arm);
    GroveLimb limb;
    limb.anchor = GroveSpine(tree, t);
    limb.run = GroveDirection(angle) * reach;
    limb.rise = root ? -tree.height * .125 - .68 : rise;
    limb.bend = (root ? -.21 : .16) * reach;
    limb.radius = tree.radius * (root ? .73 : .39 - arm * .022);
    return limb;
}

float3 GroveBough(GroveLimb limb, float t)
{
    return limb.anchor + t * limb.run + GroveUp * (limb.rise * t + limb.bend * (4 * t * (1 - t)));
}

void GroveWood(inout GroveVertex o, uint vertex, GroveTree tree, uint part, bool palm)
{
    bool trunk = GroveKind() == 0;
    float2 uv = trunk ? GroveCell(vertex, 12, 8) : GroveCell(vertex, 6, 3);
    float t = uv.y;
    float angle = GroveTau * uv.x;
    float3 center;
    float radius;
    float3 axis;
    if (trunk)
    {
        center = GroveSpine(tree, t);
        float flute = .71 + .29 * cos(5 * angle + tree.seed + t * 6);
        float flare = (palm ? .42 : 1.96 * flute) * exp2(-t * 18);
        radius = tree.radius * (1 + flare - t * (palm ? .38 : .91));
        axis = GroveUp;
    }
    else
    {
        GroveLimb limb = GroveArm(tree, part);
        center = GroveBough(limb, t);
        axis = normalize(limb.run + GroveUp * (limb.rise + 4 * limb.bend * (1 - 2 * t)));
        radius = limb.radius * (1 - t * .93);
    }
    float3 side = trunk ? float3(1, 0, 0) : normalize(cross(axis, GroveUp));
    o.normal = side * cos(angle) + cross(side, axis) * sin(angle);
    o.world = center + o.normal * radius;
    o.uv = uv * float2(tree.radius * (trunk ? 6 : 2), tree.height * (trunk ? 1 : .28));
    o.pigment = float2(Hash(tree.seed), palm ? 1 : 0);
}

float3 GroveVinePath(float3 start, float drop, float seed, float t)
{
    float a = seed + t * 8;
    float3 curl = GroveDirection(a) * .14 + GroveDirection(a * 2.6) * .038;
    return start + t * (curl + GroveWind(start, seed) * (.34 * t) - GroveUp * drop);
}

void GroveVine(inout GroveVertex o, uint vertex, GroveTree tree, uint part)
{
    float seed = tree.seed + 6 * part;
    GroveLimb limb = GroveArm(tree, part * 3);
    float3 start = GroveBough(limb, 2.0 / 3.0);
    float drop = (start.y - tree.root.y) * (.37 + .57 * Hash(seed + 11));
    // The first 144 vertices form the rope. A pair of heart-shaped leaves grows at each joint.
    if (vertex < 144)
    {
        float2 tube = GroveCell(vertex, 3, 8);
        o.normal = GroveDirection(tube.x * GroveTau);
        o.world = GroveVinePath(start, drop, seed, tube.y) + o.normal * (.034 - .018 * tube.y);
        o.uv = float2(tube.x * .2, tube.y * drop);
        o.pigment = float2(Hash(seed), 0);
    }
    else
    {
        uint leaf = (vertex - 144) / 6;
        float2 uv = GroveCell(vertex % 6, 1, 1);
        float3 base = GroveVinePath(start, drop, seed, (leaf / 2 + 1) * .125);
        float3 dir = GroveDirection(seed + leaf * 2.89);
        float size = .22 + .27 * Hash(seed + leaf);
        o.world = base + size * ((dir - .69 * GroveUp) * uv.y + cross(dir, GroveUp) * (uv.x - .5) * .86);
        o.normal = normalize(GroveUp + dir * .69);
        o.uv = float2(2 * uv.x - 1, uv.y);
        o.pigment = float2(Hash(seed + leaf), 1);
    }
}

void GroveSpray(inout GroveVertex o, uint vertex, GroveTree tree, uint part, uint blade)
{
    // A fan of 24 twigs grows around each branch end. Each carries seven opposing pairs of leaflets.
    GroveLimb limb = GroveArm(tree, part / 24);
    float seed = tree.seed + part * 17;
    float2 uv = GroveCell(vertex, 1, 1);
    float3 dir = GroveDirection(part * 2.39996 + tree.seed + .57 * Hash(seed));
    float size = 1.55 + 1.33 * Hash(seed + 1);
    float3 tangent = normalize(dir + GroveUp * (Hash(seed + 2) * 1.9 - .61));
    float3 side = normalize(cross(dir, GroveUp) + GroveUp * (Hash(seed + 3) - .5));
    // Place the petiole on the rendered three-segment limb, including the chord under each bend.
    float section = 3 - 1.53 * Hash(seed + 4);
    float a = floor(section) / 3;
    float3 base = lerp(GroveBough(limb, a), GroveBough(limb, a + 1.0 / 3.0), frac(section));
    float3 gust = GroveWind(base, seed) * .19;
    float3 axis = size * tangent + gust;
    if (blade < 14)
    {
        // A paired blade occupies one seventh of the twig. Both sides share the same line of
        // attachment even in high winds. Only the free edge receives torsion and flutter.
        float k = seed + 113 * blade;
        float row = blade / 2u;
        float t = (row + .5) / 7;
        float signSide = (blade & 1) ? 1 : -1;
        float3 n = normalize(cross(side, tangent));
        float reach = (.22 + .17 * Hash(k + 19)) * sqrt(4 * t * (1 - t));
        float flutter = WindStrength * (.045 + .16 * Storm) * sin(Time * (5 + Hash(k + 1) * 5) + k);
        float3 offset = side * signSide + tangent * (.36 + .44 * Hash(k + 27))
                      + n * (Hash(k + 6) * .78 - .39 + flutter);
        float curl = (.1 + .25 * Hash(k + 12)) * (uv.x - .5);
        o.world = base + axis * ((row + uv.x) / 7) + size * reach * (offset + n * curl) * uv.y;
        o.normal = normalize(signSide * cross(offset, tangent) + (curl + .26 * uv.y) * side);
        o.uv = float2(uv.x * 2 - 1, uv.y);
        o.pigment = float2(.54 * Hash(tree.seed + 3) + .21 * Hash(seed + 7) + .25 * Hash(k + 5), Hash(k + 8));
        return;
    }
    o.world = base + axis * uv.y + side * ((uv.x - .5) * size * .69);
    o.normal = normalize(cross(side, tangent) + (.16 + .37 * uv.y) * dir + .55 * (uv.x - .5) * side);
    o.uv = float2(uv.x * 2 - 1, uv.y);
    o.pigment = float2(.66 * Hash(tree.seed + 3) + .34 * Hash(seed + 7), Hash(seed + 8));
}

void GroveSpray(inout GroveVertex o, uint vertex, GroveTree tree, uint part)
{
    GroveSpray(o, vertex, tree, part, 14u);
}

// Broad leaves and fronds share a curved midrib. Two strips across large leaves give the
// opposite sides different normals and let the outer edges roll below the stem in rain.
void GroveFrond(inout GroveVertex o, uint vertex, float3 base, float seed, uint part, uint kind)
{
    bool palm = kind == 4;
    bool banana = kind == 5;
    bool fern = kind == 6;
    float2 uv = palm || banana ? GroveCell(vertex, 2, 6) : GroveCell(vertex, 1, fern ? 6 : 2);
    float u = uv.x * 2 - 1;
    float t = uv.y;
    float k = seed + part * 31;
    float r = Hash(k + 3);
    float size = (.63 + .7 * Hash(seed + 13)) * (.76 + .37 * Hash(k + 10));
    float angle = seed + part * 2.39996 + .42 * Hash(k + 4);
    float3 dir = GroveDirection(angle);
    float3 side = cross(dir, GroveUp);
    float lengthScale = palm ? 3.75 : banana ? 1.94 : fern ? 1.28 : .49;
    float L = size * lengthScale;
    float arch = palm ? .72 : banana ? .54 : fern ? .48 : .32;
    float reach = palm ? .87 : banana ? .39 + .49 * r : fern ? .57 + .36 * r : .17 + .62 * r;
    float rise = palm ? .56 - .092 * part : banana ? 1.04 - .9 * r : fern ? .72 - .73 * r : .94 - .55 * r;
    float halfWidth = palm ? .182 : banana ? .179 : fern ? .18 : .034;
    float profile = max(.015, sin(3.141593 * t));
    float breadth = halfWidth * L * (banana ? pow(profile, .57) : fern || palm ? sqrt(profile) : 1 - t * .99);
    float fold = palm ? .49 : banana ? .29 : 0;
    float twist = .38 * sin(4 * t + k) + .12 * sin(Time * 2.3 + k) * Storm * WindStrength;
    float3 tangent = normalize(dir * reach + GroveUp * (rise + arch * (1 - 2 * t)));
    float3 normal = cross(side, tangent);
    float3 wind = GroveWind(base, k) * (.087 * L * t * t);
    float3 spine = base + L * t * (dir * reach + GroveUp * (rise + arch * (1 - t)));
    o.world = spine + wind + breadth * (side * u + normal * (twist * u - fold * abs(u)));
    o.normal = normalize(normal + side * (fold * u - twist));
    o.uv = float2(u, t);
    o.pigment = float2(.67 * Hash(seed + 71) + .33 * r, Hash(k + 7));
}

void GroveFlower(inout GroveVertex o, uint vertex, float3 base, float seed, uint part)
{
    float size = 1 + .86 * Hash(seed + 14);
    float3 stalk = GroveUp * size + GroveDirection(seed) * .14 + GroveWind(base, seed) * .105;
    if (part == 0)
    {
        float2 uv = GroveCell(vertex, 3, 1);
        o.normal = GroveDirection(GroveTau * uv.x);
        o.world = base + stalk * uv.y + o.normal * .011;
        o.uv = uv;
        o.pigment = float2(Hash(seed), 0);
        return;
    }
    // Lateral bracts alternate about the stalk, opening from the bottom up.
    float2 uv = GroveCell(vertex, 1, 3);
    float growth = part / 15.0;
    float3 dir = GroveDirection(seed + part * 3.32);
    float3 side = cross(dir, GroveUp);
    float t = uv.y;
    float u = 2 * uv.x - 1;
    float3 axis = dir * (.22 - .16 * growth) + GroveUp * (.08 + t * t * .12);
    float width = .056 * (1.18 - .43 * growth) * (.055 + sin(3.141593 * t));
    o.world = base + stalk * (.68 + .32 * growth) + axis * t + side * (u * width);
    o.normal = normalize(cross(side, axis) + side * u * .72);
    o.uv = float2(u, t);
    o.pigment = float2(Hash(seed), growth);
}

GroveVertex GroveVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    GroveVertex o = (GroveVertex)0;
    o.position = float4(0, 0, -1, 1);
    o.coverage = 1;
    uint kind = GroveKind();
    bool streamed = (Pass >= 10 && Pass <= 18) || Pass == 21;
    if (kind <= 4)
    {
        // Cull the parent crown before constructing limbs, twigs or individual blades.
        uint blade = 14;
        if (Pass == 20 || Pass == 21)
        {
            blade = instance % 14;
            instance /= 14;
        }
        uint count = kind == 0 ? 1 : kind == 1 ? 13 : kind == 2 ? 2 : kind == 3 ? 192 : 12;
        uint palmStart = streamed ? 512 : 640;
        uint id = instance / count + (kind == 4 ? palmStart : 0);
        uint part = instance % count;
        bool palm = id >= palmStart;
        GroveTree tree;
        if (streamed)
        {
            tree = GroveStreamTree(id);
            if (tree.height == 0)
                return o;
            o.coverage = 1 - smoothstep(57, 70, length(tree.root.xz - Eye.xz));
        }
        else
            tree = GrovePlantTree(id, palm);
        float3 top = tree.root + GroveUp * tree.height;
        if (kind == 3 || kind == 4)
        {
            if (GroveCulled(top - GroveUp * tree.height * .14, palm ? 9 : 11 + tree.height * .26))
                return o;
        }
        else if (GroveCulled((tree.root + top) * .5, tree.height * .65 + 5))
            return o;
        if (kind <= 1)
            GroveWood(o, vertex, tree, part, palm);
        else if (kind == 2)
            GroveVine(o, vertex, tree, part);
        else if (kind == 3)
            GroveSpray(o, vertex, tree, part, blade);
        else
            GroveFrond(o, vertex, GroveSpine(tree, 1), tree.seed, part, kind);
    }
    else
    {
        uint count = kind == 5 ? 9 : kind == 8 ? 16 : 8;
        float seed, scale;
        float3 base = GroveFloorPlant(kind, instance / count, streamed, seed, scale);
        if (scale == 0 || GroveCulled(base, kind == 5 ? 5.5 : 3.5))
            return o;
        if (kind == 8)
            GroveFlower(o, vertex, base, seed, instance % count);
        else
            GroveFrond(o, vertex, base, seed, instance % count, kind);
        if (streamed)
            o.world = base + (o.world - base) * scale;
    }
    o.position = Project(o.world);
    return o;
}

float3 GroveBark(GroveVertex i)
{
    float2 p = i.uv;
    float warp = Noise(p * float2(6, 1.5));
    p.x += .115 * warp;
    float fissure = Noise(p * float2(28, 3.4));
    float grain = Noise(p * float2(90, 14));
    float3 wood = lerp(float3(.048, .025, .015), float3(.25, .152, .088), .7 * fissure + .3 * grain);
    if (GroveKind() == 0 && i.pigment.y > .5)
    {
        float rings = frac(8.4 * p.y + .35 * warp);
        wood = lerp(wood, float3(.34, .261, .139), .38) * (.49 + .51 * smoothstep(.03, .21, rings));
    }
    float moss = smoothstep(.44, .71, .71 * Noise(p * 2.2 + 19) + .29 * grain + .14 * i.normal.y);
    return lerp(wood, float3(.065, .146, .017) * (.5 + grain), moss);
}

// Paired leaflets separated by curved cuts. Reduce the depth of the cuts as the gap becomes
// subpixel, keeping the edge irregular without sparkling through the far canopy.
float GrovePinnae(float2 uv, float phase, out float vein)
{
    float u = abs(uv.x);
    float t = uv.y;
    uint kind = GroveKind();
    float pairs = kind == 3 ? 7 : kind == 4 ? 34 : 17;
    float sweep = kind == 3 ? 1.18 : kind == 4 ? 1.73 : 1.41;
    float q = t * pairs - u * sweep + .3 * u * u + step(0, uv.x) * .32 + phase;
    float lod = smoothstep(.19, .84, fwidth(uv.y) * pairs);
    float offset = abs(frac(q) - .5);
    float lobes = sqrt(saturate(4 * u * (1 - u)));
    float halfWidth = (kind == 3 ? .54 : .41) * lobes;
    float envelope = kind == 3 ? .08 + 1.04 * sqrt(saturate(4 * t * (1 - t))) : 1;
    float rachis = lerp(.057, .009, t) - u;
    float edge = envelope - u - (.065 + .07 * phase) * offset;
    float margin = min(edge, lerp(halfWidth - offset, .4 - .32 * u, lod));
    float variation = frac(phase + floor(q) * .618) - .5;
    vein = (1 - smoothstep(.013, .052, offset) + 1.76 * variation) * (1 - lod);
    return max(rachis, margin);
}

float3 GroveLeaf(GroveVertex i, inout float3 normal)
{
    float u = abs(i.uv.x);
    float t = i.uv.y;
    float seed = i.pigment.y;
    float patina = 0;
    float vein = 0;
    float margin = 1;
    uint kind = GroveKind();
    if (Pass == 20 || Pass == 21)
    {
        // A single tapered blade and its strip of the shared twig. Keep the edge smooth at distance.
        float contour = sqrt(saturate(4 * t * (1 - t))) * (1 - .19 * t);
        margin = max(.022 - t, contour - u);
        float rib = t * 10 - u * 1.62 + seed;
        vein = cos(rib * GroveTau) * (1 - smoothstep(.15, .58, fwidth(rib)));
        normal += .1 * i.uv.x * float3(1, .4, -.6);
    }
    else if (kind == 3 || kind == 4 || kind == 6)
        margin = GrovePinnae(i.uv, seed, vein);
    else if (kind == 2)
        margin = sqrt(saturate(4 * t * (1 - t))) * (1.19 - .62 * t) - u;
    else if (kind == 5)
    {
        float rib = t * 34 - u * 2.9 + u * u + seed;
        float detail = 1 - smoothstep(.21, .73, fwidth(rib));
        float grooves = sin(GroveTau * rib) * detail;
        float split = smoothstep(.64, .96, Hash2(float2(floor(rib), seed + sign(i.uv.x))));
        float rip = split * (1 - smoothstep(.016, .12, abs(frac(rib) - .5))) * detail;
        margin = 1 - u - .029 * (1 + grooves) - rip * .81;
        vein = .36 * grooves;
        normal.y += .132 * grooves * u;
        float2 leafSpace = i.uv * float2(8, 44) + seed;
        patina = smoothstep(.58, .91, Noise(leafSpace * .46) + .14 * u) * (.11 + .44 * t);
        // The waxy lamina beads water. Filter the refracting rims away below pixel scale.
        float2 d = frac(leafSpace) - .5;
        float random = Hash2(floor(leafSpace));
        d += .45 * (frac(random * float2(13, 79)) - .5);
        float bead = Wet * (1 - smoothstep(.035, .15, fwidth(leafSpace.y)));
        bead *= 1 - smoothstep(.11 * random, .16 * random + .001, length(d));
        normal.xz += d * (5 * bead);
        vein += 3 * bead;
    }
    clip(margin);
    float midrib = 1 - smoothstep(.008, .033, u);
    float3 shade = float3(.022, .153, .049);
    float3 lime = float3(.243, .492, .047);
    float3 leaf = lerp(shade, lime, i.pigment.x * i.pigment.x);
    leaf = lerp(leaf, float3(.39, .25, .039), patina);
    leaf *= .82 + .33 * t + .12 * vein + .34 * midrib;
    leaf += float3(.057, .048, .009) * (1 - smoothstep(0, .035, margin));
    if (kind == 8)
    {
        if (seed == 0)
            return float3(.19, .31, .036);
        float3 petal = lerp(float3(.93, .016, .012), float3(.97, .13, .029), i.pigment.x);
        return lerp(petal, float3(1, .67, .026), smoothstep(.66, .92, t)) * (.64 + .5 * t);
    }
    return leaf;
}

float4 GrovePS(GroveVertex i) : SV_Target
{
    if (Reflecting)
        clip(i.world.y - ReflectionHeight);
    // Thin out close foliage when the flight passes through the crown.
    float coverage = i.coverage * smoothstep(.26, .93, length(i.world - Eye));
    if (coverage < 1)
    {
        // Shared screen-door fade for every part of a tree, without alpha sorting the canopy.
        float threshold = frac(52.982 * frac(dot(floor(i.position.xy), float2(.06711056, .00583715))));
        clip(coverage - threshold);
    }
    uint kind = GroveKind();
    bool wood = kind < 2 || (kind == 2 && i.pigment.y == 0);
    float3 n = i.normal;
    float3 albedo;
    if (wood)
        albedo = GroveBark(i);
    else
        albedo = GroveLeaf(i, n);

    // Use the same projected dapple field as the shafts in the atmosphere pass.
    float3 p = i.world;
    float2 q = p.xz + (22 - p.y) * Sun.xz / Sun.y;
    float gap = smoothstep(.51, .86, Noise(q * .21 + Time * .017)) * smoothstep(.25, .66, Noise(q * .71));
    float sky = saturate((p.y - 3) * .053);
    float light = lerp(.17, .94, gap) + .48 * sky;
    float3 view = normalize(Eye - p);
    n = normalize(n);
    float facing = dot(n, Sun);
    float scatter = pow(saturate(dot(-view, Sun)), 3);
    float sun = wood ? saturate(facing) : .29 + .71 * abs(facing);
    float transmission = wood ? 0 : (.22 + .83 * scatter) * (1 - saturate(dot(n, view)));
    float ambient = .15 + .13 * sky + .08 * n.y;
    if (kind >= 4)
        ambient *= .52 + .48 * smoothstep(0, .44, i.uv.y);
    float3 diffuse = ambient * lerp(float3(.69, 1, .96), float3(.69, 1, 1.38), Storm);
    diffuse += light * (1 - .86 * Storm) * (sun + transmission) * float3(1.19, 1, .67);
    diffuse += Flash * float3(.91, 1.12, 1.61) * (.6 + .4 * abs(n.y));

    float3 h = normalize(view + Sun);
    float wax = pow(saturate(abs(dot(n, h))), lerp(26, 86, Wet));
    float grazing = pow(1 - saturate(abs(dot(n, view))), 4);
    float spec = wax * (.09 + .46 * Wet) * light * (1 - .73 * Storm);
    spec += grazing * (.014 + .062 * Wet) * (.38 + sky);
    if (wood)
        spec *= .21;
    float3 color = albedo * diffuse * (1 - .16 * Wet) + spec * float3(.91, 1, 1.04) * (1 + Flash);
    if (kind == 3)
    {
        float can = Noise(p.xz * .22 + p.y * .09);
        float shade = .22 + .76 * smoothstep(.24,.85,can + n.y * .16);
        color *= shade * lerp(float3(.48,.82,1.23),float3(1,.92,.58),Noise(p.xz * .11));
    }
    color += GIIntensity * Indirect(p, n, view, albedo, .7);
    return float4(Haze(p, color), 1);
}

#endif
