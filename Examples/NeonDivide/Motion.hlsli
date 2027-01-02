#ifndef NEON_DIVIDE_MOTION
#define NEON_DIVIDE_MOTION

// A two-sided triangle list. Each cell contributes six vertices.
//                         hull    glass   wheels  fittings   wake     cells
// 0   2 chase cars        32x24   24x16   4x40x8   64x8x3    128     4096
// 1  32 street cars       12x12    8x8    4x8x4     8x6x3             480
// 2  40 air taxis         same as street cars
// 3 128 pedestrians       2x8x3 + 12x4x3                             192
static const float MotionTau = 6.28318530718;
static const uint MBody = 0, MCanopy = 1, MWheel = 2, MTrim = 3, MLamp = 4, MCloth = 5, MJet = 6;

struct MotionVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 local : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float3 pigment : TEXCOORD4;
    nointerpolation uint kind : TEXCOORD5;
};

float2 MotionTurn(float2 p, float a)
{
    float s, c;
    sincos(a, s, c);
    return float2(c * p.x - s * p.y, s * p.x + c * p.y);
}

float2 MotionCircle(float u)
{
    float a = frac(u) * MotionTau;
    return float2(cos(a), sin(a));
}

// Rounded rectangular sections, with a waist behind the shoulders and a
// lower nose. Each end closes against a flat bulkhead under the lamp bezels.
float3 MotionHull(float2 uv, bool glass)
{
    float2 ring = MotionCircle(uv.x);
    float t = uv.y * 2 - 1;
    if (glass)
    {
        float z = sin(t * 1.57079633);
        float r = sqrt(saturate(1 - z * z));
        float2 d = sign(ring) * pow(abs(ring), .77) * r;
        return float3(d.x * (.81 - .08 * z), .715 + d.y * (.56 - .126 * z), -.13 + 1.61 * z);
    }
    float z = sin(t * 1.57079633) * 2.39;
    float arch = exp2(-3.7 * pow(abs(abs(z) - 1.47), 2));
    float width = .996 + .176 * arch - .029 * z;
    float2 edge = sign(ring) * pow(abs(ring), .50);
    float2 d = abs(t) >= 1 ? float2(0, 0) : edge;
    float crest = .31 - .043 * z + .132 * arch * d.x * d.x;
    return float3(width * d.x, .159 + crest * (1 + d.y), z);
}

void MotionPanels(inout MotionVertex v, float2 uv, bool glass, float3 paint)
{
    // Centre differences across the loft give continuous normals across
    // triangle boundaries, including the silhouette reflections.
    float2 eps = float2(.001, 0);
    float3 tangent = MotionHull(uv + eps, glass) - MotionHull(uv - eps, glass);
    float3 spine = MotionHull(uv + eps.yx, glass) - MotionHull(uv - eps.yx, glass);
    v.local = MotionHull(uv, glass);
    v.normal = uv.y <= 0 || uv.y >= 1 ? float3(0, 0, sign(uv.y - .5)) : normalize(cross(tangent, spine));
    v.pigment = paint;
    v.uv = uv;
    v.kind = glass ? MCanopy : MBody;
}

// A tapered oval section along an arbitrary axis. The end rings close to
// points just past the two shoulders. The guide fixes the first radial axis.
void MotionSpindle(inout MotionVertex v, float2 uv, float3 a, float3 b, float3 guide,
                   float2 radii, float taper, float bevel, float3 color, uint kind)
{
    float3 dir = normalize(b - a);
    float3 binormal = normalize(cross(dir, guide));
    float3 tangent = cross(binormal, dir);
    float2 cs = MotionCircle(uv.x);
    float t = saturate(uv.y * 3 - 1);
    float cap = step(.99, uv.y) - step(uv.y, .01);
    float2 offset = cs * radii * lerp(1, taper, t) * (1 - abs(cap));
    v.local = lerp(a, b, t) + dir * (cap * bevel) + tangent * offset.x + binormal * offset.y;
    v.normal = normalize((tangent * cs.x * radii.y + binormal * cs.y * radii.x) * (1 - abs(cap)) + dir * cap);
    v.pigment = color;
    v.uv = uv;
    v.kind = kind;
}

static const float2 MotionRim[9] = {
    float2(-.148, 0), float2(-.151, .326), float2(-.141, .388),
    float2(-.113, .41), float2(.102, .41), float2(.136, .394),
    float2(.151, .331), float2(.128, .290), float2(.144, 0)
};

void MotionWheel(inout MotionVertex v, uint cell, float2 corner, bool closeUp, float flight, float3 lamp)
{
    uint sides = closeUp ? 40 : 8;
    uint wheel = cell / (closeUp ? 320 : 32);
    float side = (wheel & 1) ? 1 : -1;
    uint band = ((cell / sides) % (closeUp ? 8 : 4) + (uint)corner.y) * (closeUp ? 1 : 2);
    float2 ring = MotionCircle((cell % sides + corner.x) / sides);
    float2 profile = MotionRim[band];
    float face = clamp((float(band) - 3.5) * .44, -1, 1);
    float3 p = float3(side * profile.x, ring * profile.y);
    float3 n = normalize(float3(side * face, ring * (1 - abs(face))));
    // Fold out the axles and cant the wheel motors down into lift fans.
    p.xy = MotionTurn(p.xy, -side * flight * 1.57079633);
    n.xy = MotionTurn(n.xy, -side * flight * 1.57079633);
    v.local = p + float3(side * (1.057 + flight * .379), .41 + .08 * flight, wheel < 2 ? -1.47 : 1.47);
    v.normal = n;
    v.uv = ring * profile.y;
    v.pigment = lamp;
    v.kind = MWheel;
}

// Fittings are modelled once on the starboard side and mirrored across the
// keel. The first four pairs also survive on the traffic level of detail.
void MotionFitting(inout MotionVertex v, uint part, float2 uv, float side, float flight,
                   float3 paint, float3 accent)
{
    const float3 carbon = float3(.026, .034, .052);
    const float3 stop = float3(9, .055, .013);
    const float3 ice = float3(6.1, 9.8, 13.6);
    const float3 alloy = float3(.31, .36, .44);
    float3 a, b;
    float2 r;
    float3 col = carbon;
    uint material = MTrim;
    float taper = 1, bevel = .018;
    float spoiler = 1.041 + .19 * flight;
    float span = 1.203 + .62 * flight;
    if (part == 0) // Continuous tail chevron
    {
        a = float3(.046, .662, -2.478);
        b = float3(.94, .758, -2.441);
        r = float2(.028, .022);
        col = stop;
        material = MLamp;
    }
    else if (part == 1)
    {
        a = float3(.42, .464, 2.474);
        b = float3(.909, .53, 2.41);
        r = float2(.032, .028);
        col = ice;
        material = MLamp;
    }
    else if (part == 2) // Side sill with inset light pipe
    {
        a = float3(1.081, .201, -.999);
        b = float3(1.022, .164, 1.001);
        r = float2(.082, .103);
        taper = .59;
    }
    else if (part == 3)
    {
        a = float3(1.182, .189, -.977);
        b = float3(1.087, .174, .993);
        r = float2(.016, .011);
        col = accent;
        material = MLamp;
    }
    else if (part == 4) // Recessed bezels
    {
        a = float3(0, .649, -2.39);
        b = float3(.978, .756, -2.347);
        r = float2(.119, .086);
        bevel = .091;
    }
    else if (part == 5)
    {
        a = float3(.362, .457, 2.38);
        b = float3(.923, .52, 2.326);
        r = float2(.091, .094);
        bevel = .077;
    }
    else if (part == 6)
    {
        a = float3(.53, .39, 2.453);
        b = float3(.915, .454, 2.409);
        r = float2(.011, .018);
        col = accent;
        material = MLamp;
    }
    else if (part == 7)
    {
        a = float3(.66, .646, -2.475);
        b = float3(.956, .679, -2.422);
        r = float2(.012, .022);
        col = stop * .79;
        material = MLamp;
    }
    else if (part == 8) // Splitters and diffuser
    {
        a = float3(-.006, .16, 2.41);
        b = float3(.965, .171, 2.299);
        r = float2(.031, .14);
        bevel = .12;
    }
    else if (part == 9)
    {
        a = float3(0, .159, -2.373);
        b = float3(1.04, .197, -2.294);
        r = float2(.051, .146);
        bevel = .093;
    }
    else if (part < 13)
    {
        float x = .125 + .245 * (part - 10);
        a = float3(x, .181, -2.573);
        b = float3(x * .89, .132, -1.879);
        r = float2(.111, .018);
        taper = .41;
    }
    else if (part == 13) // Axial exhaust and hot ceramic collar
    {
        a = float3(.645, .403, -2.265);
        b = float3(.654, .402, -2.545);
        r = float2(.166, .203);
        col = alloy * .38;
        taper = .886;
    }
    else if (part == 14)
    {
        a = float3(.654, .402, -2.542);
        b = float3(.654, .402, -2.57);
        r = float2(.114, .146);
        col = accent * (.81 + flight);
        material = MLamp;
    }
    else if (part == 15)
    {
        a = float3(.654, .402, -2.568);
        b = a - float3(.006, .025, .081 + flight * (.92 + .123 * sin(Time * 29 + side)));
        r = float2(.094, .119);
        taper = .133;
        col = accent;
        material = MJet;
    }
    else if (part == 16) // Active swept wing and pylons
    {
        a = float3(.615, .818, -1.84);
        b = float3(.742, spoiler, -2.218);
        r = float2(.072, .044);
        taper = .77;
    }
    else if (part == 17)
    {
        a = float3(-.009, spoiler - .038, -2.129);
        b = float3(span, spoiler + .041, -2.284);
        r = float2(.045, .193);
        col = paint;
        taper = .69;
    }
    else if (part == 18)
    {
        a = float3(.016, spoiler - .035, -2.317);
        b = float3(span, spoiler + .04, -2.419);
        r = float2(.012, .012);
        col = stop * .71;
        material = MLamp;
    }
    else if (part == 19)
    {
        a = float3(span - .02, spoiler, -2.087);
        b = float3(span + .057, spoiler + .105 + .2 * flight, -2.496);
        r = float2(.113, .035);
        taper = .46;
        col = paint;
    }
    else if (part == 20) // Intakes, cameras and shoulder blades
    {
        a = float3(1.087, .375, -.916);
        b = float3(.995, .458, .459);
        r = float2(.17, .043);
        taper = .18;
    }
    else if (part == 21)
    {
        a = float3(1.118, .255, -.865);
        b = float3(1.013, .532, .775);
        r = float2(.049, .054);
        taper = .405;
        col = paint;
    }
    else if (part == 22)
    {
        a = float3(.779, .815, .509);
        b = float3(1.191, .902, .534);
        r = float2(.026, .039);
        col = alloy;
    }
    else if (part == 23)
    {
        a = float3(1.205, .919, .398);
        b = float3(1.165, .898, .653);
        r = float2(.063, .112);
        taper = .39;
        col = paint;
    }
    else if (part == 24)
    {
        a = float3(.473, 1.078, -.758);
        b = float3(.823, .923, -2.105);
        r = float2(.088, .087);
        taper = .442;
        col = paint;
    }
    else if (part == 25)
    {
        a = float3(.507, 1.142, -.799);
        b = float3(.822, .952, -2.105);
        r = float2(.012, .015);
        col = accent;
        material = MLamp;
    }
    else if (part < 30) // Rear deck cooling louvres
    {
        float t = float(part - 26);
        a = float3(.057, 1.051 - .029 * t, -1.417 - .152 * t);
        b = float3(.649 + .025 * t, .984, -1.36 - .151 * t);
        r = float2(.029, .079);
        taper = .81;
    }
    else if (part == 30)
    {
        a = float3(.591, .865, 1.11);
        b = float3(.773, .623, 2.319);
        r = float2(.045, .088);
        taper = .48;
        col = paint;
    }
    else
    {
        a = float3(.601, .897, 1.123);
        b = float3(.803, .644, 2.315);
        r = float2(.014, .014);
        col = ice * .49;
        material = MLamp;
    }
    MotionSpindle(v, uv, a, b, float3(0, 1, 0), r, taper, bevel, col, material);
    v.local.x *= side;
    v.normal.x *= side;
}

// Recycle whole traffic lanes outside the chase camera's range. The position
// of every visible vehicle follows absolute scene time, including on seeks.
float MotionWrap(float z, float start, float span)
{
    return start + frac((z - start) / span) * span;
}

float3 MotionPalette(float seed)
{
    if (seed < .19)
        return float3(.08, .26, .52);
    if (seed < .37)
        return float3(.86, .36, .043);
    if (seed < .54)
        return float3(.57, .59, .64);
    if (seed < .68)
        return float3(.36, .022, .111);
    if (seed < .79)
        return float3(.031, .43, .38);
    return float3(.062, .064, .123);
}

float3 PedestrianOrigin(uint id){
 float seed=Hash(id+41);
 float side=id&1?1:-1;
 float dir=id&2?-1:1;
 float speed=dir>0?1.26:1.14;
    float z = (id / 4) * 5.75 + seed * 3.3 + dir * Time * speed;
    z = MotionWrap(z, Eye.z - 92, 184);
    float3 pos = float3(side * (10.57 + dir * .524 + .38 * (seed - .5)), 0, z);
 return pos;
}
float3 TrafficOrigin(uint id,bool air){
 float seed=Hash(id+110);
 float lane=id&1?1:-1;
        uint level = id % 10 / 2;
        float speed = air ? 25 + level * 2 : 12;
        float period = air ? 92 : 24;
        float z = (air ? id / 10 : id / 2) * period + period * .46 * seed + Time * speed * lane;
        float range = air ? 368 : 384;
        z = MotionWrap(z, Eye.z - .5 * range, range);
        float y = air ? 20 + 28 * level + 1.67 * sin(Time * .741 + id) : 0;
        float3 pos = float3(lane * (air ? 8.94 : 7.19), y, z);
 return pos;
}
void MotionPedestrian(inout MotionVertex v, uint id, uint cell, float2 corner)
{
    float seed = Hash(id + 41);
    float side = id & 1 ? 1 : -1;
    float dir = id & 2 ? -1 : 1;
    float speed = dir > 0 ? 1.26 : 1.14;
    float3 pos=PedestrianOrigin(id);
    if (dot(pos - Eye, Forward) < -2)
        return;

    bool core = cell < 48;
    uint piece = core ? cell / 24 : 2 + (cell - 48) / 12;
    uint sides = core ? 8 : 4;
    float2 uv = (float2(cell % sides, (cell / sides) % 3) + corner) / float2(sides, 3);
    float phase = Time * speed * 4.99 + seed * MotionTau;
    float stepPhase = phase + (piece & 1 ? 3.14159265 : 0);
    float swing = sin(stepPhase);
    float lift = saturate(cos(stepPhase));
    float hip = .894 + .028 * cos(phase * 2);
    float s = piece & 1 ? 1 : -1;
    float3 foot = float3(.117 * s, .093 + .125 * lift, .316 * swing);
    float3 knee = float3(.126 * s, .48 + .065 * lift, .187 * swing + .126 * lift + .055);
    float3 shoulder = float3(.194 * s, hip + .504, .049 + .043 * swing);
    float3 elbow = float3(.253 * s, hip + .241, .045 - .16 * swing);
    float3 wrist = float3(.245 * s, hip + .018 + .042 * swing * swing, .169 - .295 * swing);
    float3 jacket = MotionPalette(Hash(id + 311)) * (.44 + seed);
    float3 pants = float3(.039, .051, .096) * (1 + seed);
    float3 skin = lerp(float3(.164, .064, .031), float3(.867, .541, .367), Hash(id + 88));
    float3 a, b, col;
    float2 r;
    float bevel = .047, taper = .93;
    float3 guide = float3(1, 0, 0);
    if (piece == 0)
    {
        a = float3(0, hip + .667, .068);
        b = a + float3(.024 * sin(phase), .14, -.025);
        r = float2(.107, .116);
        col = skin;
        bevel = .061;
    }
    else if (piece == 1)
    {
        a = float3(0, hip - .122 - .108 * seed, -.026);
        b = float3(.016 * sin(phase), hip + .511, .046);
        r = float2(.207, .15);
        col = jacket;
        taper = 1.092;
        bevel = .131;
    }
    else if (piece < 4)
    {
        a = float3(.115 * s, hip, 0);
        b = knee;
        r = float2(.108, .109);
        col = pants;
        taper = .79;
    }
    else if (piece < 6)
    {
        a = knee;
        b = foot;
        r = float2(.09, .091);
        col = pants;
        taper = .65;
    }
    else if (piece < 8)
    {
        a = foot - float3(0, .026, .054);
        b = foot + float3(0, -.028 + .058 * lift, .182);
        r = float2(.079, .064);
        col = jacket * .524 + .086;
    }
    else if (piece < 10)
    {
        a = shoulder;
        b = elbow;
        r = float2(.084, .089);
        col = jacket;
        bevel = .067;
    }
    else if (piece < 12)
    {
        a = elbow;
        b = wrist;
        r = float2(.074, .076);
        col = jacket;
        taper = .73;
    }
    else if (piece == 12) // Hood or hair
    {
        a = float3(0, hip + .676 - seed * .067, .008);
        b = float3(.026 * sin(phase), hip + .849, .05);
        r = float2(.131, .128);
        col = seed > .48 ? jacket : pants;
    }
    else // Sling pack
    {
        a = float3(.016, hip + .096, -.15);
        b = float3(-.049, hip + .49, -.124);
        r = float2(.161, .107);
        col = pants;
    }
    MotionSpindle(v, uv, a, b, guide, r, taper, bevel, col, MCloth);
    v.world = pos + v.local * float3(dir, 1, dir) * (.889 + .179 * Hash(id + 989));
    v.normal.xz *= dir;
    v.position = Project(v.world);
}

void MotionWake(inout MotionVertex v, uint id, float2 corner, float flight, float3 color)
{
    // Stretched droplets slide outwards off the rear contact patches. On
    // takeoff the two fans shed short, faster trails behind the thrusters.
    float s = id & 1 ? 1 : -1;
    float seed = Hash(8 + id);
    float t = frac(Time * (2.79 + 1.3 * seed) + Hash(64 + id));
    float age = t + corner.y * (.015 + .038 * seed);
    float spray = (.19 + .64 * Hash(id + 18)) * age * (1 - age);
    float x = lerp(1.013 + seed * (.18 + .86 * age), .654 + .141 * sin(24 * seed), flight);
    float y = lerp(.047 + spray, .4 + .137 * cos(24 * seed + age * 4), flight);
    v.local = float3(s * x + (corner.x - .5) * (.009 + .019 * seed) * (1 - t),
                     y + corner.x * .006, -1.69 - flight * .885 - age * (3.7 + 2.2 * seed));
    v.pigment = lerp(float3(.43, .617, .94), color * .663, flight) * (1 - t) * (seed + .25);
    v.normal = float3(0, 1, 0);
    v.kind = MLamp;
}

float3 MotionFrame(float3 p, float roll, float pitch, float yaw)
{
    p.xy = MotionTurn(p.xy, roll);
    p.yz = MotionTurn(p.yz, -pitch);
    p.xz = MotionTurn(p.xz, -yaw);
    return p;
}

MotionVertex MotionVS(uint vertex : SV_VertexID, uint id : SV_InstanceID)
{
    id=VisibleIDs[4+Pass*128+id].x;
    MotionVertex v = (MotionVertex)0;
    v.position = float4(0, 0, -1, 1);
    uint cell = vertex / 6;
    uint k = vertex % 6;
    float2 corner = float2(k == 1 || k == 2 || k == 4, k == 2 || k == 4 || k == 5);
    if (Pass == 3)
    {
        MotionPedestrian(v, id, cell, corner);
        return v;
    }

    bool closeUp = Pass == 0;
    float3 pos = Hero(Time);
    float3 paint = id == 0 ? float3(.96, .235, .033) : float3(.121, .135, .218);
    float3 accent = id == 0 ? float3(.021, 3.1, 5.6) : float3(2.13, .276, 6.8);
    float flight = smoothstep(24.4, 25.9, Time);
    float3 scale = 1;
    float yaw = .0472 * cos(.59 * Time);
    float roll = .162 * sin(.59 * Time) * flight;
    float u = saturate((Time - 24) / 18);
    float pitch = atan((118.0 * 6 / 360) * u * (1 - u)) * smoothstep(24, 24.6, Time);
    if (closeUp && id == 1)
    {
        pos.x = -2.8;
        pos.z -= 9;
        yaw = 0;
        roll *= -.6;
    }
    if (!closeUp)
    {
        float seed = Hash(id + 110);
        float lane = id & 1 ? 1 : -1;
        bool air = Pass == 2;
        pos=TrafficOrigin(id,air);
        if (dot(pos - Eye, Forward) < -4)
            return v;
        flight = air ? 1 : 0;
        roll = air ? .117 * sin(.87 * Time + id) : 0;
        pitch = air ? .039 * cos(Time * .741 + id) * lane : 0;
        yaw = lane > 0 ? 0 : 3.14159265;
        scale = float3(.78 + .12 * seed, .92 + .44 * seed, .73 + .39 * seed);
        paint = MotionPalette(Hash(id + 38));
        accent *= .46;
    }

    uint hullEnd = closeUp ? 768 : 144;
    uint glassEnd = closeUp ? 1152 : 208;
    uint wheelEnd = closeUp ? 2432 : 336;
    if (cell < glassEnd)
    {
        bool glass = cell >= hullEnd;
        uint sides = glass ? (closeUp ? 24 : 8) : (closeUp ? 32 : 12);
        uint rows = glass ? (closeUp ? 16 : 8) : (closeUp ? 24 : 12);
        uint j = glass ? cell - hullEnd : cell;
        float2 uv = (float2(j % sides, j / sides) + corner) / float2(sides, rows);
        MotionPanels(v, uv, glass, paint);
    }
    else if (cell < wheelEnd)
        MotionWheel(v, cell - glassEnd, corner, closeUp, flight, accent);
    else if (cell < 3968)
    {
        uint sides = closeUp ? 8 : 6;
        uint j = cell - wheelEnd;
        uint part = j / (sides * 3);
        float2 uv = (float2(j % sides, (j / sides) % 3) + corner) / float2(sides, 3);
        MotionFitting(v, part / 2, uv, part & 1 ? 1 : -1, flight, paint, accent);
    }
    else
        MotionWake(v, cell - 3968, corner, flight, accent);

    v.world = pos + MotionFrame(v.local * scale, roll, pitch, yaw);
    v.normal = MotionFrame(v.normal / scale, roll, pitch, yaw);
    v.position = Project(v.world);
    return v;
}

// The near chase car uses the same lit DXR district as the road. Keep the
// road's mirror pass independent of its own texture and avoid tracing twice.
float3 TraceCity(float3 origin, float3 dir, out float dist);

float3 MotionEnvironment(float3 p, float3 r, bool polished)
{
    float3 sky = float3(.059, .118, .245) + .165 * saturate(r.y);
    float3 ground = float3(.042, .056, .083);
    float3 env = lerp(ground, sky, smoothstep(-.11, .26, r.y));
    if (polished && Pass == 0 && MirrorPass == 0 && !(Flags & 8) && r.y > -.28)
    {
        float dist;
        float3 reflected = TraceCity(p + .017 * r, r, dist);
        env = lerp(env, reflected, smoothstep(-.28, .04, r.y));
    }
    // Broad specular strips from the two rows of roadside luminaires.
    float3 rim = r.x > 0 ? float3(.081, .79, 1.24) : float3(1.43, .078, .413);
    float row = .54 + .46 * sin(p.z * .806 + r.z * 11.0);
    float strip = exp2(-172 * abs(r.y - .35 + .125 * r.z)) + .33 * exp2(-67 * abs(r.y + .064));
    return env + rim * row * (.12 + 2.67 * strip) * abs(r.x);
}

float3 MotionRotor(MotionVertex v, float3 reflection)
{
    float radius = length(v.uv);
    float angle = atan2(v.uv.y, v.uv.x + .00001);
    float speed = Pass == 0 ? 20 : Pass == 1 ? 12 : 26;
    float spin = angle - Time * speed / .41;
    if (radius > .329)
    {
        float groove = smoothstep(.41, .8, cos(49 * spin + 69 * abs(v.local.x)));
        float emboss = exp2(-395 * abs(radius - .351)) + exp2(-256 * abs(radius - .388));
        return (.031 + .032 * emboss + .129 * reflection) * (1 - .37 * groove);
    }
    // Curved split spokes over a ventilated brake rotor, with a stationary
    // caliper. Only the hub and spokes reference the rolling angular phase.
    float blade = abs(frac((spin + .91 * radius) * 9 / MotionTau) - .5);
    float spoke = 1 - smoothstep(.074, .115, abs(blade - .141));
    float vent = smoothstep(.51, .93, cos(34 * spin)) * smoothstep(.18, .23, radius);
    float3 disc = float3(.102, .116, .141) * (1 - .88 * vent);
    float caliper = smoothstep(.91, .96, cos(angle - .36)) * smoothstep(.11, .178, radius);
    float3 wheel = lerp(disc, float3(.912, .126, .014), caliper);
    float3 alloy = float3(.281, .319, .393) + .537 * reflection;
    wheel = lerp(wheel, alloy, max(spoke, 1 - smoothstep(.061, .078, radius)));
    wheel = lerp(wheel, .32 * alloy, smoothstep(.251, .269, radius));
    float ring = 1 - smoothstep(.008, .014, abs(radius - .296));
    float hub = 1 - smoothstep(.004, .009, abs(radius - .066));
    return wheel + v.pigment * (ring + hub + .53 * exp2(-45 * abs(radius - .296)));
}

float3 MotionLivery(float3 p, float3 paint, float flight)
{
    float x = abs(p.x);
    float arch = length(float2(p.y - .41, abs(p.z) - 1.47));
    if (x > .807 && arch < .441 * (1 - flight))
        discard;
    float3 carbon = float3(.014, .021, .039);
    if (x > .793 && arch < .473)
        paint = lerp(carbon, paint, flight);
    if (abs(p.z) > 2.344 && p.y < (p.z > 0 ? .455 : .64))
    {
        float2 pattern = p.xy * float2(27, 31);
        pattern.x += frac(.5 * floor(pattern.y));
        float mesh = smoothstep(.313, .44, length(frac(pattern) - .5));
        paint = carbon * (.36 + 2.71 * mesh);
    }
    if (p.y < .263)
        paint = carbon;
    if (p.y > .54)
    {
        float stripe = abs(x - .212 - .026 * p.z);
        paint = lerp(carbon, paint, smoothstep(.054, .064, stripe));
        paint = lerp(float3(.747, .703, .622), paint, smoothstep(.009, .013, abs(stripe - .088)));
    }
    float seam = abs(abs(p.z + .053) - (.806 - .21 * (p.y - .516)));
    if (x > .925 && p.y > .224)
        paint *= .23 + .77 * smoothstep(.003, .011, seam);
    return paint;
}

float4 MotionPS(MotionVertex v) : SV_Target
{
    // A fixed, listener-centred ring keeps traffic stationary under camera rotations.
    // Fade before a wrapped origin could be seen at either edge.
    if (Pass != 0)
    {
        float end = Pass == 3 ? 88 : Pass == 2 ? 178 : 186;
        float coverage = 1 - smoothstep(end * .78, end, abs(v.world.z - Eye.z));
        float dither = frac(52.982 * frac(dot(floor(v.position.xy), float2(.06711056, .00583715))));
        clip(coverage - dither - .00001);
    }
    float3 p = v.local;
    float3 c = v.pigment;
    float3 eye = normalize(Eye - v.world);
    float3 n = normalize(v.normal);
    float3 r = reflect(-eye, n);
    float f = pow(1 - saturate(abs(dot(eye, n))), 4);
    float flight = Pass == 2 ? 1 : Pass == 1 ? 0 : smoothstep(24.4, 25.9, Time);
    if (v.kind == MBody)
        c = MotionLivery(p, c, flight);
    if (v.kind == MCanopy && p.y < .613)
        discard;
    if (v.kind == MJet)
    {
        float plume = saturate((-p.z - 2.57) / (.109 + flight));
        float heat = .91 + .09 * sin(63 * p.z + 47 * Time);
        c = (c + 1) * heat * (1 - .93 * plume);
    }
    else if (v.kind != MLamp)
    {
        float3 env = MotionEnvironment(v.world, r, v.kind == MBody || v.kind == MCanopy);
        float3 key = normalize(float3(.47, .81, -.41));
        float3 fill = float3(.226, .237, .313) + .72 * saturate(dot(n, key));
        fill += float3(.056, .228, .416) * saturate(n.x) + float3(.424, .041, .122) * saturate(-n.x);
        float3 spec = float3(.73, .84, 1.18) * (pow(saturate(dot(r, key)), 48) * 1.7);
        if (v.kind == MWheel)
            c = MotionRotor(v, env);
        else if (v.kind == MCanopy)
        {
            float3 tint = float3(.017, .056, .101);
            float pillar = abs(p.z - .226 + .61 * p.y);
            float window = smoothstep(.017, .041, pillar) * smoothstep(.747, .806, p.y);
            c = lerp(c * fill, tint, window) + env * (.267 + .68 * f) + spec;
        }
        else if (v.kind == MCloth)
        {
            float tape = 1 - smoothstep(.022, .051, abs(v.uv.y - .569));
            c = c * fill + .11 * f + tape * c * 1.67;
        }
        else
        {
            float coat = v.kind == MBody ? .22 : .109;
            c = c * fill + env * (coat + .53 * f) + spec * .641;
            c *= .61 + .39 * smoothstep(.094, .551, p.y);
        }
    }
    return float4(Fog(v.world, max(c, 0)), 1);
}
#endif
