#ifndef shipTempestIncluded
#define shipTempestIncluded

// Metres in the moving frame of the ship. Bow +Z, starboard +X.
struct shipSurface
{
    float distance;
    float3 normal;
    float material;
    float3 local;
};

float shipGrain(float2 cell)
{
    float3 v = frac(cell.xyx * float3(0.1031, 0.1030, 0.0973));
    v += dot(v, v.yzx + 33.33);
    return frac((v.x + v.y) * v.z);
}

float3 shipInverse(float3 rd)
{
    return (2 * step(0, rd) - 1) / max(1e-7, abs(rd));
}

float2 shipBounds(float3 origin, float3 inv, float3 extent)
{
    float3 a = -origin * inv;
    float3 b = extent * abs(inv);
    float3 nearT = a - b;
    float3 farT = a + b;
    return float2(max(nearT.x, max(nearT.y, nearT.z)), min(farT.x, min(farT.y, farT.z)));
}

float3 shipFace(float3 p)
{
    float3 q = abs(p);
    float3 axis = q.x > max(q.y, q.z) ? float3(1,0,0) :
                  (q.y > q.z ? float3(0,1,0) : float3(0,0,1));
    return axis * sign(p);
}

void shipBox(float3 ro, float3 rd, float3 inv, float3 center, float3 extent, float id, inout shipSurface hit)
{
    float2 span = shipBounds(ro - center, inv, extent);
    if (span.x > 0 && span.x <= span.y && span.x < hit.distance)
    {
        hit.distance = span.x;
        hit.local = ro + rd * span.x - center;
        hit.normal = shipFace(hit.local / extent);
        hit.material = id;
    }
}

// Clip by paired tangent planes along the narrowing ends. Flare increases
// towards the stem. Use the continuous tangent for wet metal highlights.
void shipHull(float3 ro, float3 rd, float3 inv, inout shipSurface hit)
{
    float2 span = shipBounds(ro, inv, float3(14,7,80));
    if (span.x > span.y || span.y <= 0)
        return;

    [loop]
    for (int j = 0; j < 8; ++j)
    {
        bool bow = j < 5;
        float u = bow ? (j + 1) * 0.2 : (j - 4) / 3.0;
        float cut = bow ? 13.65 : 4.25;
        float slope = 2 * cut * u / (bow ? 36.0 : -21.0);
        float flare = bow ? 0.48 * u : 0.12 * u;
        float bound = 14 + slope * (bow ? 44 : -59) + cut * u * u - flare * 7;
        float2 offset = float2(ro.x, -ro.x) + (slope * ro.z - flare * ro.y);
        float2 rate = float2(rd.x, -rd.x) + (slope * rd.z - flare * rd.y);
        float2 crossing = (bound - offset) * (step(0, rate) * 2 - 1) / max(abs(rate), 1e-7);
        span.x = max(span.x, max(rate.x < 0 ? crossing.x : -1e5, rate.y < 0 ? crossing.y : -1e5));
        span.y = min(span.y, min(rate.x >= 0 ? crossing.x : 1e5, rate.y >= 0 ? crossing.y : 1e5));
    }
    if (span.x > 0 && span.x <= span.y)
    {
        hit.distance = span.x;
        float3 p = ro + rd * span.x;
        float forward = saturate((p.z - 44) / 36);
        float aft = saturate((-p.z - 59) / 21);
        hit.normal = normalize(float3(sign(p.x), -0.48 * forward - 0.12 * aft, 0.758 * forward - 0.405 * aft));
        if (abs(p.z) > 79.998)
            hit.normal = float3(0, 0, sign(p.z));
        if (abs(p.y) > 6.998)
            hit.normal = float3(0, sign(p.y), 0);
        hit.material = 1;
        hit.local = p;
    }
}

void shipCargo(float3 ro, float3 rd, float3 inv, inout shipSurface hit)
{
    float2 span = shipBounds(ro - float3(0, 12.2, 10), inv, float3(12.5, 5.2, 56.2));
    if (span.x <= min(span.y, hit.distance) && span.y > 0)
    {
        [loop]
        for (int j = -4; j <= 4; ++j)
        {
            float height = j == 4 ? 2.6 : (abs(j) == 1 || j == -3 ? 5.2 : 3.9);
            float width = j == 4 ? 7.5 : (j == 3 ? 10.0 : 12.5);
            shipBox(ro, rd, inv, float3(0, 7 + height, 10 + j * 12.5), float3(width, height, 6.05), 2, hit);
        }
    }

}

// Independent world-space cargo. The two ends buckle about the middle rib.
void shipLoose(float3 eye, float3 ray, float t, inout shipSurface hit)
{
    float s,c;
    sincos(cargoPose.w,s,c);
    float2x2 inverseRoll=float2x2(c,s,-s,c);
    float3 o=eye-cargoPose.xyz;
    float pitchSin,pitchCos;
    sincos(cameraAngles.y,pitchSin,pitchCos);
    float2x2 inversePitch=float2x2(pitchCos,-pitchSin,pitchSin,pitchCos);
    o.yz=mul(inversePitch,o.yz);
    ray.yz=mul(inversePitch,ray.yz);
    o.xy=mul(inverseRoll,o.xy);
    float3 v=float3(mul(inverseRoll,ray.xy),ray.z);
    float damage=waterContact.x<0 ? 0 : smoothstep(0,.17,t-waterContact.x)*
                  saturate((waterContact.w-4)/12);
    [unroll] for(int end=-1;end<=1;end+=2)
    {
        float a,b;
        sincos(end*damage*.38,a,b);
        float2x2 fold=float2x2(b,-a,a,b);
        float3 q=float3(o.x,mul(fold,o.yz));
        float3 d=float3(v.x,mul(fold,v.yz));
        float previous=hit.distance;
        shipBox(q,d,shipInverse(d),float3(0,0,end*3.025),float3(1.25,1.3,3.025),3,hit);
        if(hit.distance<previous)
        {
            hit.local.z+=end*3.025;
            hit.normal.yz=mul(hit.normal.yz,fold);
            hit.normal.xy=mul(hit.normal.xy,inverseRoll);
            hit.normal.yz=mul(hit.normal.yz,inversePitch);
        }
    }
}

void shipTopsides(float3 ro, float3 rd, float3 inv, inout shipSurface hit)
{
    float2 span = shipBounds(ro - float3(0, 20.5, -58), inv, float3(13, 14, 16));
    if (span.x <= min(span.y, hit.distance) && span.y > 0)
    {
        shipBox(ro, rd, inv, float3(0, 13.1,-56), float3(9.4,6.1,7.4), 4, hit);
        shipBox(ro, rd, inv, float3(0, 20.7,-55), float3(12.6,1.5,6.4), 5, hit);
        shipBox(ro, rd, inv, float3(0, 22.35,-55), float3(12.95,0.15,6.8), 6, hit);
        shipBox(ro, rd, inv, float3(0, 14.6,-67), float3(3.4,7.6,3.3), 7, hit);
        shipBox(ro, rd, inv, float3(0, 28,-55), float3(0.23,5.5,0.23), 6, hit);
        shipBox(ro, rd, inv, float3(0, 30,-55), float3(3.3,0.10,0.16), 6, hit);
        shipBox(ro, rd, inv, float3(0, 26,-55), float3(4.7,0.12,0.22), 6, hit);
        shipBox(ro, rd, inv, float3(0, 33.75,-55), float3(0.31,0.25,0.31), 8, hit);
        shipBox(ro, rd, inv, float3(4,23.35,-52), float3(0.9,0.85,0.9), 4, hit);
        shipBox(ro, rd, inv, float3(-4,23.35,-52), float3(0.9,0.85,0.9), 4, hit);
    }
    shipBox(ro, rd, inv, float3(0,11.5,73), float3(0.15,4.5,0.15), 6, hit);
    shipBox(ro, rd, inv, float3(0,16.2,73), float3(0.25,0.2,0.25), 8, hit);
    shipBox(ro, rd, inv, float3(0,8.1,68), float3(3.2,1.1,1.9), 6, hit);

    [unroll]
    for (int side = -1; side <= 1; side += 2)
    {
        float3 base = float3(side * 13.7, 7.55, -7.5);
        shipBox(ro, rd, inv, base + float3(0,0.55,0), float3(0.065,0.065,52.5), 6, hit);
        shipBox(ro, rd, inv, base, float3(0.05,0.04,52.5), 6, hit);
        float along = ro.z + rd.z * ((base.x - ro.x) * inv.x);
        float post = clamp(round(along / 3), -20, 15);
        shipBox(ro, rd, inv, float3(base.x,7.55,3 * post), float3(0.065,0.55,0.065), 6, hit);
        float lamp = clamp(round(along / 12), -5, 3);
        shipBox(ro, rd, inv, float3(base.x,8.27,12 * lamp), float3(0.16,0.15,0.24), 9, hit);
        shipBox(ro, rd, inv, float3(side * 12.5,22.7,-49), float3(0.29,0.2,0.29), 10, hit);
    }
}

float3 shipPaint(float3 p, float3 n)
{
    if (n.y > 0.9)
    {
        float seam = step(0.97, frac(p.z * 0.4));
        float safety = 1 - smoothstep(0.06, 0.10, abs(abs(p.x) - 12.9));
        return lerp(float3(0.11, 0.15, 0.16) * (1 - seam * 0.5), float3(0.76, 0.47, 0.15), safety);
    }

    float2 uv = float2(abs(n.z) > 0.9 ? p.x : p.z, p.y);
    float3 steel = lerp(float3(0.32,0.044,0.025), float3(0.052,0.116,0.154), step(0.65, p.y));
    float2 plate = uv / float2(5, 1.45);
    float2 joint = abs(frac(plate + 0.5) - 0.5);
    steel *= (0.82 + 0.28 * shipGrain(floor(plate))) * (0.65 + 0.35 * step(0.028, min(joint.x * 3, joint.y)));
    float streak = shipGrain(float2(floor(uv.x * 6), 13));
    float rust = saturate(3 * streak - 2.1) * saturate((uv.y + 6 * streak - 6.3) * 0.25);
    steel = lerp(steel, float3(0.32, 0.106, 0.043), rust);
    if (abs(uv.y - 5.97) < 0.13 || abs(uv.y - 6.83) < 0.12)
        steel = float3(0.78, 0.59, 0.26);

    // Painted twin chevrons near the bow, draft graduations, and hawse pipe.
    float motif = abs(uv.x - 55 + abs(uv.y - 3.68) * 1.2);
    if (abs(uv.y - 3.68) < 1.65 && (motif < 0.57 || abs(motif - 1.75) < 0.27))
        steel = float3(0.84,0.87,0.80);
    float ticks = min(abs(uv.x - 63), abs(uv.x + 66));
    if (ticks < 0.27 + 0.19 * step(0.5, frac(uv.y)) && frac(uv.y * 2) < 0.23 && uv.y < 4)
        steel = float3(0.89,0.87,0.74);
    float hole = length((uv - float2(71,4.4)) * float2(0.73,1));
    if (hole < 0.8)
        steel = hole < 0.6 ? float3(0.006,0.008,0.009) : float3(0.35,0.31,0.26);
    return steel;
}

float3 shipContainer(shipSurface hit, float3 p)
{
    bool loose = hit.material == 3;
    float3 box = float3(1.25, 1.30, 6.05);
    float3 n = loose ? shipFace(hit.local / box) : hit.normal;
    float3 grid = (p - float3(0,7,0) - n * 0.005) / (box * 2);
    float3 q = loose ? hit.local : float3((frac(grid.xy) - 0.5) * box.xy * 2, hit.local.z);
    float3 cell = floor(grid);
    float id = shipGrain(float2(cell.x + cell.y * 17, floor((p.z - 3.75) / 12.5)));
    float3 paint = id < 0.19 ? float3(0.68,0.34,0.045) : id < 0.38 ? float3(0.072,0.24,0.22) :
                   id < 0.58 ? float3(0.50,0.081,0.042) : id < 0.83 ? float3(0.07,0.18,0.35) :
                   float3(0.57,0.58,0.52);
    if (loose)
        paint = float3(0.93,0.13,0.028);

    bool endCap = abs(n.z) > 0.5;
    float2 uv = float2(endCap ? q.x : q.z, abs(n.y) > 0.5 ? q.x : q.y);
    float2 border = float2(endCap ? 1.25 : 6.05, abs(n.y) > 0.5 ? 1.25 : 1.3) - abs(uv);
    float edge = min(border.x, border.y);
    float rib = sin(uv.x * 17.14);
    paint *= 0.82 + 0.18 * clamp(2.4 * rib, -1, 1);
    paint *= 0.76 + 0.28 * shipGrain(floor(uv * float2(8,1.2)));
    if (edge < 0.13)
        paint *= edge < 0.053 ? 0.14 : 1.52;
    else if (endCap)
    {
        float latch = min(abs(abs(uv.x) - 0.83), abs(abs(uv.x) - 0.32));
        if (latch < 0.042)
            paint = float3(0.43,0.46,0.45);
        if (abs(uv.x) < 0.038)
            paint *= 0.15;
    }
    else if (abs(n.y) < 0.5)
    {
        float emblem = abs(uv.x + 0.38 * uv.y + 2.8);
        if ((emblem < 0.34 || abs(emblem - 0.76) < 0.16) && abs(uv.y) < 0.68)
            paint = float3(0.87,0.88,0.78) * (0.88 + rib * 0.12);
        if (uv.x > 4.05 && uv.x < 5.62 && uv.y > 0.43 && uv.y < 0.92 && frac(uv.y * 6) < 0.62)
            paint = float3(0.79,0.82,0.78);
    }
    return paint;
}

// After the 80 x 128 ocean field, each station stores port, centre and
// starboard depths. The station widths match Dynamics::WashProfile.
float3 shipDeckRow(uint i)
{
    uint k = 10240 + 3 * i;
    return float3(displacement[k], displacement[k + 1], displacement[k + 2]);
}

float shipDeckWidth(float z)
{
    float bow = saturate((z - 44) / 36);
    float aft = saturate((-z - 59) / 21);
    return 14 - 13.65 * bow * bow - 4.25 * aft * aft;
}

// Keep the segment interval where a linear clearance is nonnegative.
float2 shipClipDeck(float a, float b)
{
    if (min(a, b) >= 0)
        return float2(0, 1);
    if (max(a, b) < 0)
        return float2(1, 0);
    float edge = a / (a - b);
    return a < 0 ? float2(edge, 1) : float2(0, edge);
}

// x is distance outboard, y is height above deck, z is the station fraction.
// Clip to one tapered half of a bay. A submerged entry through a rail hits
// the vertical edge of the sheet. Return 2 for misses (outside [0,1]).
float shipDeckPatch(float3 a, float3 b, float2 widths, float2 centre, float2 rail, out float depth)
{
    depth = 0;
    float wa = lerp(widths.x, widths.y, a.z);
    float wb = lerp(widths.x, widths.y, b.z);
    float2 inner = shipClipDeck(a.x, b.x);
    float2 outer = shipClipDeck(wa - a.x, wb - b.x);
    float lo = max(inner.x, outer.x);
    float hi = min(inner.y, outer.y);
    if (lo > hi)
        return 2;

    // The vertical gap times width is quadratic along the clipped ray:
    // (height - centre) * width + x * (centre - rail). Take the first
    // root even if a grazing ray enters and leaves between dry endpoints.
    float ca = lerp(centre.x, centre.y, a.z);
    float cb = lerp(centre.x, centre.y, b.z);
    float4 start = float4(a.y - ca, a.x, wa, ca - lerp(rail.x, rail.y, a.z));
    float4 end = float4(b.y - cb, b.x, wb, cb - lerp(rail.x, rail.y, b.z));
    float4 q = lerp(start, end, lo);
    float4 d = (hi - lo) * (end - start);
    float C = dot(q.xy, q.zw);
    float u = 0;
    if (C > 0)
    {
        float A = dot(d.xy, d.zw);
        float B = dot(q.xy, d.zw) + dot(d.xy, q.zw);
        float disc = B * B - 4 * A * C;
        if (disc < 0 || (B >= 0 && A >= 0))
            return 2;
        float root = sqrt(max(0, disc));
        // Avoid cancellation for a shallow slope, including a planar patch.
        if (B < 0)
            u = 2 * C / (root - B);
        else
            u = -(B + root) / (2 * A);
        if (u > 1)
            return 2;
    }
    float f = lerp(lo, hi, u);
    float4 surface = q + d * u;
    depth = lerp(a.y, b.y, f) - surface.x - surface.y * surface.w / surface.z;
    return depth > 0.002 ? f : 2;
}

void shipDeckWater(float3 ro, float3 rd, float3 inv, inout shipSurface hit)
{
    // The solver caps depth at one metre. Clip to the nearest solid before
    // traversing intersected bays front to back (at most 40, usually one).
    float2 span = shipBounds(ro - float3(0, 7.501, 0), inv, float3(14, 0.499, 80));
    span.x = max(0.001, span.x);
    span.y = min(hit.distance, span.y);
    if (span.x >= span.y)
        return;

    float3 a = ro + span.x * rd;
    float3 b = ro + span.y * rd;
    a.yz = (a.yz - float2(7, -80)) * float2(1, 0.25);
    b.yz = (b.yz - float2(7, -80)) * float2(1, 0.25);
    int first = clamp((int)floor(a.z), 0, 39);
    int last = clamp((int)floor(b.z), 0, 39);
    int direction = last >= first ? 1 : -1;
    int count = abs(last - first) + 1;
    [loop]
    for (int k = 0; k < count; ++k)
    {
        int i = first + k * direction;
        float3 lower = shipDeckRow(i);
        float3 upper = shipDeckRow(i + 1);
        if (all(max(lower, upper) <= 0.002))
            continue;

        float2 nearEdge = shipClipDeck(a.z - i, b.z - i);
        float2 farEdge = shipClipDeck(i + 1 - a.z, i + 1 - b.z);
        float lo = max(nearEdge.x, farEdge.x);
        float hi = min(nearEdge.y, farEdge.y);
        if (lo > hi)
            continue;
        float3 p = lerp(a, b, lo) - float3(0, 0, i);
        float3 q = lerp(a, b, hi) - float3(0, 0, i);
        float z = i * 4 - 80;
        float2 widths = float2(shipDeckWidth(z), shipDeckWidth(z + 4));
        float2 centre = float2(lower.y, upper.y);
        float leftDepth, rightDepth;
        float left = shipDeckPatch(float3(-p.x, p.yz), float3(-q.x, q.yz), widths, centre,
                                   float2(lower.x, upper.x), leftDepth);
        float right = shipDeckPatch(p, q, widths, centre, float2(lower.z, upper.z), rightDepth);
        if (min(left, right) <= 1)
        {
            hit.distance = lerp(span.x, span.y, lerp(lo, hi, min(left, right)));
            hit.normal = float3(0, 1, 0);
            hit.material = 11;
            hit.local.y = left < right ? leftDepth : rightDepth;
            return;
        }
    }
}

// Lag zero is in the live profile. The following 51 rail pairs per station
// are stored time-major at 30 Hz, from 1/30 to 1.70 seconds ago.
float shipRailDepth(uint i, uint side, float blend, uint lag)
{
    if (lag == 0)
    {
        uint live = 10240 + 3 * i + 2 * side;
        return lerp(displacement[live], displacement[live + 3], blend);
    }
    uint k = 10363 + (lag - 1) * 82 + 2 * i + side;
    return lerp(displacement[k], displacement[k + 2], blend);
}

float shipRunoff(float3 p)
{
    float station = clamp((p.z + 80) * 0.25, 0, 40);
    uint i = min((uint)station, 39u);
    uint side = p.x > 0 ? 1u : 0u;
    float fallTime = sqrt(2 * max(0, 7 - p.y) / 9.81);
    float age = min(51.0, 30 * fallTime);
    uint lag = min((uint)age, 50u);
    return lerp(shipRailDepth(i, side, station - i, lag),
                shipRailDepth(i, side, station - i, lag + 1), age - lag);
}

float ShipHit(float3 ro, float3 rd, float t, float flash, float3 eye, float3 ray, out float3 color)
{
    color = 0;
    float3 inv = shipInverse(rd);
    float2 span = shipBounds(ro - float3(6.5,13,0), inv, float3(20.6,21.1,80.1));


    shipSurface hit;
    hit.distance = 1e5;
    hit.normal = 0;
    hit.material = 0;
    hit.local = 0;
    if(span.x<=span.y && span.y>0 && span.x<hit.distance)
    {
        shipHull(ro,rd,inv,hit);
        shipCargo(ro,rd,inv,hit);
        shipTopsides(ro,rd,inv,hit);
        shipDeckWater(ro, rd, inv, hit);
    }
    shipLoose(eye,ray,t,hit);
    [branch]
    if (hit.material == 0)
        return 1e5;

    float3 p = ro + rd * hit.distance;
    float3 n = hit.normal;
    float3 paint = float3(0.47,0.52,0.54);
    float3 emit = 0;
    float3 amber = float3(1,0.53,0.19);
    [branch]
    if(hit.material==11)
    {
        float2 flow=p.xz+float2(sin(t*2),t*8);
        float foam=mistT(flow*float2(.68,.33))+.4*mistT(flow*2.8);
        float wash=hit.local.y;
        color=lerp(float3(.036,.12,.17),float3(.58,.74,.82),
                   smoothstep(.38,1.4,foam+wash*.35)*smoothstep(.002,.10,wash))*(.7+flash);
        return hit.distance;
    }
    if (hit.material == 1)
        paint = shipPaint(p, n);
    else if (hit.material <= 3)
        paint = shipContainer(hit, p);
    else if (hit.material <= 5 && abs(n.y) < 0.5)
    {
        bool wheelhouse = hit.material == 5;
        float2 pane = float2(abs(n.z) > 0.5 ? p.x : p.z, p.y - 7);
        pane /= wheelhouse ? float2(1.52,3.05) : float2(2.1,3.05);
        float2 window = abs(frac(pane) - 0.5);
        if (window.y > 0.438)
            paint *= 0.39;
        if (all(window < (wheelhouse ? float2(0.437,0.28) : float2(0.22,0.16))))
        {
            float light = shipGrain(floor(pane));
            paint = float3(0.017,0.052,0.086);
            if (light > (wheelhouse ? 0.14 : 0.63))
                emit = lerp(amber, float3(0.6,0.93,1), step(0.84,light)) * (0.47 + light * 1.53);
        }
    }
    else if (hit.material == 7)
        paint = p.y > 20 ? float3(0.026,0.034,0.043) : float3(0.56,0.084,0.036);
    else if (hit.material == 8)
        emit = p.z > 0 ? float3(5,5,4.6) : float3(8,0.09,0.025) * (0.13 + 0.87 * step(0.6, frac(t * 0.74)));
    else if (hit.material == 9)
        emit = amber * 8;
    else if (hit.material == 10)
        emit = p.x > 0 ? float3(0.05,6,1.1) : float3(7,0.025,0.015);

    float3 moon = normalize(float3(-0.4,0.6,0.55));
    float3 sky = float3(0.092,0.148,0.233) * (1 + 0.55 * n.y);
    float3 direct = float3(0.36,0.51,0.69) * saturate(dot(n,moon));
    float3 lightning = flash * float3(1.7,2.1,2.5) * (0.55 + 0.45 * n.y);
    float3 lampDelta = float3(abs(p.x) - 13.7, p.y - 8.27, p.z - 12 * clamp(round(p.z / 12), -5, 3));
    float3 localLight = amber * 3.5 / (1 + dot(lampDelta,lampDelta));
    float wet = pow(saturate(dot(reflect(rd,n),moon)), 52);
    float rim = pow(1 - saturate(dot(-rd,n)), 4) * 0.24;
    color = emit + paint * (sky + direct + lightning + localLight) + (wet + rim) * (sky + lightning * 0.4);
    // Water entrained over the gunwale breaks into separate falling ribbons.
    if(hit.material==1 && abs(n.x)>.5) {
        float fromDeck=max(0,7-p.y);
        float station=shipRunoff(p);
        float2 streak=float2(p.z*.78+sin(p.y*2+t*5)*.035,p.y*.19+t*1.8);
        float run=mistT(streak)+.34*mistT(streak*float2(7,2));
        float sheet=smoothstep(.72,1.12,run+station*.45)*saturate(station*4);
        sheet*=exp(-.18*fromDeck);
        color=lerp(color,float3(.43,.65,.76)*(.58+flash+run*.48),sheet);
    }
    return hit.distance;
}

#endif
