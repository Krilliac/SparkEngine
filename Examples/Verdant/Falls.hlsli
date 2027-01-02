#ifndef VERDANT_FALLS_HLSLI
#define VERDANT_FALLS_HLSLI

// All distances in metres. Keep the distances to opaque terrain, the two water
// levels and the falling sheet in the same ray parameter until compositing.
static const float vfLip = 54.5;
static const float vfDrop = 24.0;
static const float vfImpact = 50.076; // vfLip - 2 * sqrt(2 * vfDrop / g)
static const float vfMiss = 1e4;

float3 vfDaylight()
{
    return lerp(float3(1.0, 1.0, .97), float3(.24, .34, .43), Storm)
           + Flash * float3(.92, 1.33, 1.92);
}

// Keep the light pools on the stones and water aligned to the shafts in PostPS.
float vfCanopyLight(float3 p)
{
    float2 q = p.xz + (22 - p.y) * Sun.xz / Sun.y;
    float gap = smoothstep(.51, .86, Noise(q * .21 + Time * .017)) * smoothstep(.25, .66, Noise(q * .71));
    return (1 - Storm) * lerp(.15, 1.0, gap);
}

float3 vfSky(float3 rd)
{
    float mu = saturate(dot(Sun, rd));
    float height = saturate(rd.y);
    float3 horizon = lerp(float3(.77, 1.08, 1.04), float3(.3, .43, .52), Storm);
    float3 zenith = lerp(float3(.095, .36, .66), float3(.046, .09, .17), Storm);
    float3 sky = lerp(horizon, zenith, sqrt(height));
    float3 sun = float3(1.0, .77, .42) * (1.0 - Storm);
    sky += sun * (1.7 * pow(mu, 18) + 3.4 * pow(mu, 370) + 24 * smoothstep(.99992, .999975, mu));

    // Advect the cloud base more slowly than the broken high cloud above it.
    float2 uv = rd.xz / (.16 + height);
    float2 wind = float2(.027, -.009) * Time;
    float high = Fbm(uv * 2.8 + wind * 1.6);
    float2 base = uv * 1.47 + wind + high * .34;
    float density = Fbm(base) + .28 * Storm;
    float body = smoothstep(.44, .71, density);
    float shadow = Fbm(base + Sun.xz * .21);
    float rim = saturate(.86 - shadow + 2.2 * (density - .28 * Storm - shadow));
    float3 cloud = lerp(float3(.38, .55, .64), float3(.04, .079, .13), Storm);
    cloud += vfDaylight() * (rim * rim * 1.2 + .13 * high);
    cloud += sun * pow(mu, 12) * (1 - body) * 2.7;
    sky = lerp(sky, cloud, body * smoothstep(.01, .18, height));
    sky += Flash * float3(.7, 1.04, 1.5) * (1.6 - high);

    // Three parallax ridgelines. Irregular crown edges break up the skyline
    // without drawing thousands of far-field trees through the haze.
    float2 dir = rd.xz / max(.01, length(rd.xz));
    float elevation = rd.y / max(.01, length(rd.xz));
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        float range = 370.0 - float(i) * 105.0;
        float2 land = (Eye.xz + dir * range) * .017 + float(i) * 11.7;
        float ridge = Fbm(land);
        float edge = .102 - .057 * float(i) + .53 * ridge + .014 * Noise(land * 53);
        float depth = edge - elevation - Eye.y / range;
        float tips = smoothstep(.57, .85, Noise(land * 31 + depth * 63));
        float3 forest = float3(.027, .094, .055) * (.38 + .86 * ridge + .85 * tips);
        float mist = saturate(.7 - .22 * float(i) + .24 * Storm + .54 * max(depth, 0));
        float3 mountains = lerp(forest * vfDaylight(), horizon * (.77 + Flash), mist);
        sky = lerp(sky, mountains, smoothstep(-.001, .001, depth));
    }
    return sky;
}

float vfTerrain(float3 rd, float limit)
{
    float t = .06 / max(dot(rd, Forward), .1);
    float previous = t;
    [loop]
    for (int i = 0; i < 92; ++i)
    {
        float3 p = Eye + t * rd;
        if (t > limit || (p.y > 41 && rd.y >= 0))
            break;

        // Bounds on the shared Ground() before its scarp starts at z >= 41.8.
        // Skip air above the valley and the guaranteed submerged channel.
        float gap = p.y - 41;
        [branch]
        if (p.z < 41.7)
        {
            float shore = abs(p.x - Bank(p.z)) - WidthAt(p.z);
            float lowerBound = p.y - clamp(.58 * shore + .56, -3.0, 9.2);
            gap = lowerBound > .35 ? lowerBound : p.y - Ground(p.xz);
        }
        else if (p.y <= 41)
            gap = p.y - Ground(p.xz);

        [branch]
        if (gap <= 0)
        {
            [loop]
            for (int j = 0; j < 8; ++j)
            {
                float middle = .5 * (previous + t);
                float3 q = Eye + rd * middle;
                if (q.y > Ground(q.xz))
                    previous = middle;
                else
                    t = middle;
            }
            return t;
        }
        if (t >= limit)
            break;

        float stride = max(.105 + .008 * t, .47 * gap);
        if (p.z < 41.7 && rd.z > 0)
            stride = min(stride, (41.7 - p.z) / rd.z + .01);
        else if (p.z >= 41.7 && p.z < 60)
            stride = min(stride, 1.7);
        previous = t;
        t = min(t + stride, limit);
    }
    return vfMiss;
}

// Warped cellular ridges form chipped blocks on the scarp and smaller stones
// on the stream bed. Return a tangent-space gradient and distance to the joint.
float3 vfStone(float2 p)
{
    float2 tile = floor(p);
    float2 delta = frac(p);
    float nearest = 8, second = 8;
    float2 gradient = 0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        float2 cell = float2(i % 3, i / 3) - 1;
        float seed = Hash2(tile + cell);
        float2 d = delta - cell - .15 - .7 * float2(seed, frac(seed * 37.13));
        float r = dot(d, d);
        if (r < nearest)
            gradient = d;
        second = min(second, max(r, nearest));
        nearest = min(nearest, r);
    }
    return float3(gradient, sqrt(second) - sqrt(nearest));
}

// Irregular shelves protrude from the lip into the sheet. Intersect their
// silhouettes before resolving the ribbons so the water splits around stone.
void vfShelf(float3 rd, float3 center, float3 radius, inout float depth, inout float3 normal)
{
    float3 v = (Eye - center) / radius;
    float3 d = rd / radius;
    float a = dot(d, d);
    float b = dot(d, v);
    float disc = b * b - a * (dot(v, v) - 1);
    if (disc <= 0)
        return;
    float t = (-b - sqrt(disc)) / a;
    if (t > 0 && t < depth)
    {
        float3 q = v + t * d;
        float chip = Fbm(q.xy * 3.2 + q.z * 1.7);
        t += chip * .24;
        if (t < depth)
        {
            normal = normalize(q / radius);
            depth = t;
        }
    }
}

float3 vfScarp(float3 p, float3 n, float3 rd)
{
    float2 wall = p.xy + p.z * float2(.32, .81);
    float sweep = Fbm(wall * float2(.17, .24));
    float2 warp = float2(sweep, Fbm(wall * .14 + 71)) - .5;
    float2 uv = wall + 2.71 * warp + .22 * Fbm(wall * 1.35);
    float strata = Fbm(uv * float2(.19, .38));
    float shelf = smoothstep(.29, .65, strata + .21 * warp.x);
    float3 joint = vfStone(uv * float2(.31, .42));
    float face = smoothstep(.0, .21, joint.z + .14 * warp.y);
    float moss = Fbm(uv * float2(.83, .45));
    float grit = .58 * Noise(wall * 11) + .42 * Noise(wall * 37);
    float tufts = smoothstep(.45, .72, moss + .31 * shelf + .23 * grit - .21 + .17 * n.y);
    float3 rock = lerp(float3(.051, .067, .075), float3(.35, .32, .235), face * sweep);
    float3 green = lerp(float3(.018, .078, .019), float3(.31, .45, .082), moss * grit * 1.33);
    float3 col = lerp(rock, green, tufts) * (.44 + .86 * grit);
    float3 perturbed = normalize(n + float3(joint.xy, -.12) * .77 + float3(.12, shelf - .39, 0));
    float light = saturate(dot(perturbed, float3(-.63, .72, -.27)));
    float gleam = pow(saturate(dot(perturbed, normalize(-rd + float3(-.61, .84, -.37)))), 12);
    float3 wet = .11 * gleam * float3(.61, .75, .92) * (1 - tufts) * Wet;
    float occlusion = (.42 + .58 * shelf) * (.59 + .41 * face);
    float3 ambient = lerp(float3(.94, 1, .86), float3(.47, .68, .78), Storm) + Flash;
    return (col * (.65 + light * 1.3) * occlusion + wet) * ambient + GIIntensity*Indirect(p,n,-rd,col,.52);
}

Texture2D<float4> TreeMirror : register(t10);
float3 vfTrees(float3 p,float2 slope,float3 environment)
{
    if(!Reflections || any(Resolution<2)) return environment;
    float4 h=Project(p);
    float2 uv=h.xy/max(.001,h.w)*float2(.5,-.5)+.5+float2(slope.x,-slope.y)*.035;
    float edge=smoothstep(0,.035,min(min(uv.x,uv.y),1-max(uv.x,uv.y)));
    float2 pos=saturate(uv)*Resolution-.5;
    int2 a=clamp(int2(floor(pos)),0,int2(Resolution)-2);
    float2 f=saturate(pos-a);
    float4 l=lerp(TreeMirror.Load(int3(a,0)),TreeMirror.Load(int3(a+int2(1,0),0)),f.x);
    float4 r=lerp(TreeMirror.Load(int3(a+int2(0,1),0)),TreeMirror.Load(int3(a+1,0)),f.x);
    float4 tree=lerp(l,r,f.y);
    return environment*(1-edge*tree.a)+tree.rgb*edge;
}
float2 vfWaves(float2 p, float radius, float footprint);
float3 vfRock(float3 p, float3 rd, float footprint)
{
    float e = clamp(footprint, .027, .18);
    float2 d = float2(e, 0);
    float4 h = float4(Ground(p.xz - d), Ground(p.xz + d), Ground(p.xz - d.yx), Ground(p.xz + d.yx));
    float3 normal = normalize(float3(h.x - h.y, 2 * e, h.z - h.w));
    // The pool wraps around the foot of the cliff. Blend along the bank
    // instead of cutting the material at a fixed elevation above water.
    float wallWeight = smoothstep(39, 46, p.z);
    float3 baseNormal = normal;
    if (wallWeight >= 1)
        return vfScarp(p, normal, rd);
    float3 tangent = normalize(cross(abs(normal.z) < .9 ? float3(0, 0, -1) : float3(0, -1, 0), normal));
    float3 bitangent = cross(normal, tangent);
    float2 uv = p.xz + float2(.29, 1.31) * p.y;
    float lichen = Fbm(uv * .83);
    float grain = lerp(Noise(uv * 34), .5, smoothstep(.012, .065, footprint));
    float seams = Noise(uv * 5.7);
    float scale = lerp(.57, 2.8, saturate(normal.y));
    float3 joint = vfStone(uv * float2(.76, 1.33) * scale + float2(lichen, seams) * .36);
    float exposed = smoothstep(.005, .15, joint.z + .082 * (grain - .5));
    float moss = smoothstep(.43, .69, lichen + .32 * normal.y + .14 * grain - .1);
    moss *= smoothstep(.04, .68, p.y + lichen * .3);
    float2 bump = joint.xy * (.65 - .43 * moss) + (float2(grain, seams) - .5) * .42;
    normal = normalize(normal + tangent * bump.x + bitangent * bump.y);

    float damp = max(Wet, 1 - smoothstep(.04, 1.18, p.y));
    float3 rock = lerp(float3(.053, .063, .06), float3(.28, .247, .177), seams * grain);
    rock *= lerp(.4, 1.0, exposed) * (1 - damp * .45);
    float3 green = lerp(float3(.019, .053, .008), float3(.275, .415, .061), lichen * grain * 1.36);
    float3 albedo = lerp(rock, green, moss);
    float occlusion = saturate(.86 + (p.y - dot(h, .25)) / (2 * e));
    float sun = vfCanopyLight(p);
    float3 shadowPoint = p + Sun * 8;
    sun *= smoothstep(-.7, 1.2, shadowPoint.y - Ground(shadowPoint.xz));
    float diffuse = saturate(dot(normal, Sun));
    float3 ambient = vfDaylight() * float3(.38, .54, .61) * (.38 + .62 * saturate(normal.y));
    float3 light = ambient + sun * float3(1.78, 1.46, .93) * diffuse;
    float specular = pow(saturate(dot(reflect(rd, normal), Sun)), lerp(24.0, 96.0, damp));
    float sheen = damp * (.015 + .15 * pow(1 - saturate(dot(normal, -rd)), 4));
    float3 bankColor = albedo * light * lerp(.27, 1.0, occlusion)
           + (1 - .83 * moss) * (sun * specular * (.13 + .64 * damp) + sheen * ambient);
    bankColor+=GIIntensity*Indirect(p,normal,-rd,albedo,lerp(.84,.32,damp));
    // Wet integrates rainfall along the shot. Local depressions fill first, then overflow.
    if(Puddles && Wet>.05 && baseNormal.y>.72 && p.y>0)
    {
        float2 q=p.xz;
        float basin=(Ground(q+float2(.45,0))+Ground(q-float2(.45,0))+
                     Ground(q+float2(0,.45))+Ground(q-float2(0,.45)))*.25-p.y;
        float storage=.11+.43*Noise(q*1.25)+.21*Noise(q*4.7)-clamp(3*basin,-.23,.35);
        float fill=smoothstep(.0,.09,Wet-max(.08,storage))*smoothstep(.72,.96,baseNormal.y);
        if(fill>0){
            float2 ripples=vfWaves(q,100,footprint)*.36;
            float3 pn=normalize(float3(ripples.x,1,ripples.y));
            float facing=1-saturate(dot(-rd,pn));
            float3 reflectedLight=vfDaylight()*float3(.26,.39,.49)+GIIntensity*Indirect(p,pn,-rd,albedo,.12);
            bankColor=lerp(bankColor,lerp(bankColor*.56,reflectedLight,.09+.91*pow(facing,4)),fill);
        }
    }
    if (wallWeight <= 0)
        return bankColor;
    return lerp(bankColor, vfScarp(p, baseNormal, rd), wallWeight);
}

// Intersect z = lip - speed * age, y = drop - g * age^2 / 2.
// Both roots matter above the lip. The nearer root can lie beyond the pool.
float2 vfSheet(float3 ro, float3 rd, float speed)
{
    if (abs(rd.z) < .0001)
        return float2(vfMiss, 0);
    float toLip = (vfLip - ro.z) / rd.z;
    float b = speed * rd.y / (9.81 * rd.z);
    float disc = b * b + (vfDrop - ro.y - toLip * rd.y) / 4.905;
    if (disc < 0)
        return float2(vfMiss, 0);

    float2 age = b + float2(1, -1) * sqrt(disc);
    float2 t = toLip - age * (speed / rd.z);
    float2 x = ro.x + rd.x * t;
    bool2 valid = (age >= 0) && (age <= 2.2121) && (t > .01) && (abs(x) < 4.1);
    if (valid.x && (!valid.y || t.x < t.y))
        return float2(t.x, age.x);
    return valid.y ? float2(t.y, age.y) : float2(vfMiss, 0);
}

// Launch-time coordinates carry the same flutes all the way down, naturally
// stretching them under gravity. Break the film into ropes and aerated fringes.
float4 vfRibbons(float x, float age, float layer, float footprint)
{
    float fall = saturate(age / 2.212);
    float emission = Time - age + layer * 5.83;
    float2 flow = float2(x * 1.9, emission * 2.55);
    float eddy = Fbm(flow + float2(7 * fall, 0));
    float warp = (eddy - .5) * (.37 + fall * fall * 1.23);
    float drift = .22 * sin(age * 3.35 + layer) + .57 * fall * fall * Storm;
    float u = x / (1 + .22 * fall) + warp + drift;
    float ribbon = Noise(float2(u * 3.6 + layer * 13, .48 * emission));
    float fine = Noise(float2(u * 23.7, emission * 8.3 + layer));
    fine = lerp(fine, .5, smoothstep(.017, .079, footprint));
    float gaps = smoothstep(.11, .39, ribbon + .23 * eddy - .11 * fall);
    float extent = 1 - smoothstep(2.13, 2.94, abs(u) + .39 * layer + .35 * (eddy - .5));
    float braid = lerp(.44, 1.0, gaps) * extent;
    float split = 1 - smoothstep(.08, .46, abs(u - .91 - .3 * warp));
    float flute = 1 - smoothstep(.03, .33, abs(u + 1.64 + .13 * sin(4 * age)));
    braid *= 1 - (split * .96 + flute * .85) * (1 - .4 * fall);
    float opacity = braid * saturate(.49 + .71 * gaps + .33 * (fine - .5) - .47 * layer);
    float foam = smoothstep(.13, .86, .34 * ribbon + .41 * eddy + .43 * fine + .21 * fall);
    float3 color = lerp(float3(.023, .12, .14), float3(.67, .95, .96), foam);
    color *= (.32 + .61 * ribbon + .35 * fine) * vfDaylight();
    color += float3(.41, .34, .22) * (1 - Storm) * (1 - fall) * smoothstep(.6, .94, fine);
    return float4(color, opacity);
}

float3 vfCascade(float3 ro, float3 rd, float limit, float pixelAngle, float3 background, inout float depth)
{
    // Two different launch velocities create real parallax between the rear
    // veil and forward sheet. Composite far to near, also for reflected rays.
    float2 rear = vfSheet(ro, rd, 1.41);
    float2 front = vfSheet(ro, rd, 2.0);
    float3 color = background;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        bool back = (i == 0) == (rear.x >= front.x);
        float2 hit = back ? rear : front;
        [branch]
        if (hit.x < min(limit, vfMiss))
        {
            float3 p = ro + rd * hit.x;
            float4 water = vfRibbons(p.x, hit.y, back ? 1 : 0, hit.x * pixelAngle);
            float farView = smoothstep(20, 63, length(p - Eye));
            float3 spray = Haze(p, water.rgb * (1 - .42 * farView));
            color = lerp(color, spray, water.a * (1 - .43 * farView));
            if (water.a > .42)
                depth = hit.x;
        }
    }
    return color;
}

// Integrate a clipped, soft-edged ellipsoid along the viewing ray. The
// finite interval keeps the spray behind nearby rocks and out of the sky.
float3 vfSpray(float3 rd, float limit, float3 background)
{
    float3 invRadius = 1.0 / float3(6.9, 4.9, 5.2);
    float3 origin = (Eye - float3(0, .34, vfImpact)) * invRadius;
    float3 dir = rd * invRadius;
    float t = -dot(origin, dir) / dot(dir, dir);
    float3 q = origin + t * dir;
    float r2 = 1 - dot(q, q);
    if (r2 <= 0)
        return background;
    float halfLength = sqrt(r2 / dot(dir, dir));
    float start = max(0, t - halfLength);
    float end = min(limit, t + halfLength);
    if (end <= start)
        return background;

    float density = 0;
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        float distanceToSample = lerp(start, end, (.5 + float(j)) * .25);
        float3 v = origin + dir * distanceToSample;
        float2 uv = v.xy + float2(.53, -.81) * v.z - Time * float2(.14 + Storm * .16, .43);
        float billow = Noise(uv * 4.4) + .43 * Noise(uv * 11.9);
        float radial = saturate(1 - dot(v, v));
        density += radial * radial * smoothstep(.37, 1.03, billow) * exp2(-1.8 * abs(v.y));
    }
    float opacity = 1 - exp2(-.22 * density * (end - start));
    float3 tint = vfDaylight() * float3(.77, 1.07, 1.08);
    tint += float3(.58, .42, .19) * pow(saturate(dot(rd, Sun)), 7) * (1 - Storm);
    return lerp(background, Haze(Eye + rd * (.5 * (start + end)), tint), opacity);
}

// Each impact starts inside a cell with room for its full, expanding wave
// train. Overlapping offset grids avoid seams without a neighbourhood loop.
float2 vfRain(float2 p, float t)
{
    float seed = Hash2(floor(p));
    float age = frac(t + seed);
    float2 v = frac(p) - .34 - .32 * frac(float2(13.31, 77.43) * seed + floor(t + seed) * .437);
    float r = length(v);
    float offset = r - .31 * sqrt(age);
    float slope = sin(134 * offset) * exp2(-740 * offset * offset) * (1 - age);
    slope += .96 * exp2(-870 * r * r - 23 * age);
    return v * (slope / max(r, .001));
}

float2 vfWaves(float2 p, float radius, float footprint)
{
    float2 flow = p + float2(.08, .71) * Time;
    float2 drift = float2(Noise(flow * 1.43), Noise(flow.yx * 1.16 + 17)) - .5;
    float2 uv = flow + .17 * drift;
    float2 waves = float2(Noise(uv * float2(4.7, 11.5)), Noise(uv.yx * float2(8.1, 6.7))) - .5;
    waves *= 1 - smoothstep(.03, .16, footprint);
    float2 radial = p - float2(0, vfImpact);
    float front = sin(radius * 10 - 15 * Time + 4 * drift.x) * exp2(-.26 * radius);
    float2 slope = drift * (.067 + Storm * .078) + waves * (.055 + Storm * .11);
    slope += .17 * front * radial / max(radius, .1);
    [branch]
    if (Storm > .001 && footprint < .082)
    {
        float2 rings = vfRain(p * 1.76, Time * 1.7) + vfRain(p * 2.3 + 11.3, Time * 2.1);
        slope += rings * .28 * Storm * (1 - smoothstep(.009, .082, footprint));
    }
    return slope;
}

// The waterfall reflection uses the actual two sheet intersections. Distant
// foliage is a world-space canopy proxy because the raster pass follows us.
float3 vfReflection(float3 p, float3 r, float pixelAngle, bool upper)
{
    float distanceToBank = (WidthAt(p.z) - sign(r.x) * (p.x - Bank(p.z))) / max(abs(r.x), .04);
    float wall = (vfLip - p.z) / max(.01, r.z);
    if (upper || r.z < .01)
        wall = vfMiss;
    float range = min(wall, max(.2, distanceToBank));
    float3 q = p + r * min(range, 100);
    float2 uv = q.xz + q.y * float2(.31, -.7);
    float leaf = Fbm(uv * .91);
    float crown = (range == wall ? 25 : 13) + 15 * (leaf - .5);
    float cover = smoothstep(-1.5, 1.5, crown + p.y - q.y);
    float3 forest = lerp(float3(.008, .033, .02), float3(.19, .37, .075), leaf * leaf);
    float3 sky = lerp(float3(.38, .64, .73), float3(.78, 1.02, .92), leaf);
    float3 color = lerp(sky, forest, cover) * vfDaylight();
    float glint = pow(saturate(dot(r, Sun)), 740) * (1 - Storm) * (1 - cover);
    color += float3(19, 14, 7) * glint;
    if (!upper && r.z > 0)
    {
        float unused = vfMiss;
        float3 reflectedFall = vfCascade(p, r, range + .2, pixelAngle, color, unused);
        color = lerp(color, reflectedFall, .65 - .46 * smoothstep(21, 59, range));
    }
    return color;
}

float3 vfPool(float3 p, float3 rd, float distanceToWater, float pixelAngle, bool upper)
{
    float radius = length(p.xz - float2(0, vfImpact));
    float footprint = pixelAngle * distanceToWater / max(.1, -rd.y);
    float2 slope = vfWaves(p.xz, upper ? 100 : radius, footprint);
    float3 n = normalize(float3(slope.x, 1, slope.y));
    float3 reflected = reflect(rd, n);
    reflected.y = abs(reflected.y);
    float3 reflection = vfReflection(p, reflected, pixelAngle, upper);
    if(upper==(Eye.z>54.5)) reflection=vfTrees(p,slope,reflection);
    reflection+=GIIntensity*Indirect(p,n,-rd,float3(.07,.16,.15),.1);

    // Refract through the moving surface to a stone bed. Longer submerged
    // paths absorb red much faster than green and blue.
    float waterDepth = max(.0, p.y - Ground(p.xz));
    float3 refracted = refract(rd, n, .75);
    float path = waterDepth / max(.3, -refracted.y);
    float2 bottom = p.xz + path * refracted.xz;
    float3 gravel = vfStone(bottom * 5.3);
    float seams = smoothstep(.01, .17, gravel.z);
    float stone = seams * saturate(.54 + dot(gravel.xy, float2(-.69, .92)));
    stone = lerp(stone, .37, smoothstep(.02, .15, footprint));
    float caustic = 1 - abs(2 * Noise(bottom * 4.6 + 3 * slope + .7 * Time) - 1);
    float3 bed = lerp(float3(.03, .038, .025), float3(.27, .22, .14), stone);
    float sun = vfCanopyLight(p);
    bed *= .41 + sun * (.64 + 1.27 * pow(caustic, 7));
    float3 absorption = exp2(-path * float3(2.79, 1.73, 1.31));
    float3 deep = float3(.008, .105, .084) * (.65 + sun);
    float3 transmitted = lerp(deep, bed, absorption) * vfDaylight();
    float fresnel = .025 + .975 * pow(1 - saturate(dot(-rd, n)), 5);
    float3 color = lerp(transmitted, reflection, fresnel);

    float2 stream = p.xz + float2(.07, 1.23) * Time + slope;
    float churn = Fbm(stream * 2.1);
    float2 delta = abs(p.xz - float2(0, vfImpact));
    float reach = length(float2(max(0, delta.x - 2.1), delta.y));
    float foam = upper ? smoothstep(.45, .91, churn) : saturate(1.25 - reach * .31 + .92 * (churn - .5));
    foam = smoothstep(.35, 1, foam) * (.47 + .53 * churn);
    float flecks = smoothstep(.73, .85, churn) * (1 - smoothstep(.03, .19, footprint));
    return lerp(color, vfDaylight() * float3(.91, 1.12, 1.03), saturate(foam + flecks));
}

struct vfSurface
{
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

vfSurface FallsPS(float4 pos : SV_Position, float2 uv : TEXCOORD0)
{
    float3 rd = Ray(uv);
    float pixelAngle = 2 * TanHalf / Resolution.y;
    float water = rd.y < -.0001 ? -Eye.y / rd.y : vfMiss;
    bool upper = false;
    if (Eye.y > vfDrop && rd.y < -.0001)
    {
        float t = (vfDrop - Eye.y) / rd.y;
        float2 q = Eye.xz + t * rd.xz;
        float inland = q.y - vfLip;
        float bend = 1.41 * sin(.24 * inland) + .72 * sin(.46 * inland);
        float channel = 2.17 + .58 * sin(.58 * inland + 1.32) + .83 * (Fbm(q * .47) - .5);
        if (inland >= 0 && abs(q.x - bend) < channel)
        {
            upper = true;
            water = t;
        }
    }
    if (water > 144)
        water = vfMiss;

    float land = vfTerrain(rd, min(water, 144.0));
    float depth = min(land, water);
    float3 shelfNormal = 0;
    if (rd.z > 0 && Eye.z + depth * rd.z > 48)
    {
        vfShelf(rd, float3(-3.84, 22.25, 54.1), float3(2.04, 2.56, 1.36), depth, shelfNormal);
        vfShelf(rd, float3(3.82, 22.1, 54.36), float3(1.72, 3.15, 2.09), depth, shelfNormal);
        vfShelf(rd, float3(.93, 23.55, 54.25), float3(.49, .72, 1.0), depth, shelfNormal);
        vfShelf(rd, float3(-1.62, 23.31, 54.3), float3(.46, .84, .81), depth, shelfNormal);
        if (Eye.z + depth * rd.z > 55)
        {
            vfShelf(rd, float3(-1.48, 23.55, 58.9), float3(1.79, 1.38, 2.97), depth, shelfNormal);
            vfShelf(rd, float3(3.43, 23.1, 61.11), float3(1.57, 1.82, 3.55), depth, shelfNormal);
            vfShelf(rd, float3(-2.85, 23.13, 65.4), float3(1.52, 1.42, 1.91), depth, shelfNormal);
            vfShelf(rd, float3(1.62, 23.68, 69.74), float3(2.14, .94, 2.69), depth, shelfNormal);
        }
    }
    float3 world = Eye + depth * rd;
    float3 color;
    [branch]
    if (dot(shelfNormal, shelfNormal) > .5)
        color = Haze(world, vfScarp(world, shelfNormal, rd));
    else if (land < vfMiss)
        color = Haze(world, vfRock(world, rd, pixelAngle * land));
    else if (water < vfMiss)
        color = Haze(world, vfPool(world, rd, water, pixelAngle, upper));
    else
        color = vfSky(rd);

    float limit = depth;
    color = vfCascade(Eye, rd, limit, pixelAngle, color, depth);
    color = vfSpray(rd, depth, color);
    float4 projected = Project(Eye + depth * rd);
    vfSurface result;
    result.color = float4(max(color, 0), 1);
    result.depth = depth < vfMiss ? saturate(projected.z / projected.w) : 1;
    return result;
}

#endif
