// Genesis. Distances are in metres, with the origin on the tangent plane at the port.
// The compute pass bakes a toroidal noise atlas. Linear wrap sampling is required.
static const float EarthRadius = 6371000.0;

float2 Lattice(float2 p, float2 period)
{
    p = frac(p / period) * period;
    return float2(Hash(float3(p, 13)), Hash(float3(p, 91)));
}

float4 Atlas(float2 uv)
{
    float2 grid = float2(8, 16);
    float2 fbm = 0;
    float amplitude = .51;
    [unroll] for (int k = 0; k < 5; ++k)
    {
        float2 q = uv * grid + float2(5.3, 7.7) * k;
        float2 i = floor(q), f = smoothstep(0, 1, frac(q));
        float2 lo = lerp(Lattice(i, grid), Lattice(i + float2(1, 0), grid), f.x);
        float2 hi = lerp(Lattice(i + float2(0, 1), grid), Lattice(i + 1, grid), f.x);
        fbm += amplitude * lerp(lo, hi, f.y);
        amplitude *= .5;
        grid *= 2;
    }

    float2 cells = float2(16, 32);
    float2 p = uv * cells;
    float r2 = 2;
    [unroll] for (int x = -1; x <= 1; ++x)
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        float2 i = floor(p) + float2(x, y);
        float2 delta = i + .1 + .8 * Lattice(i, cells) - p;
        r2 = min(r2, dot(delta, delta));
    }
    return float4(fbm / .988125, saturate(1 - sqrt(r2)), Hash(float3(floor(uv * float2(512, 1024)), 6)));
}

float4 WeatherMap(float2 metres, float wavelength)
{
    return CloudTex(metres * (float2(.125, .0625) / wavelength));
}

// Adjacent slices use different atlas offsets and are interpolated through the volume.
float Billow(float3 p)
{
    float3 i = floor(p), w = smoothstep(0, 1, frac(p));
    float2 shift = float2(37, 119);
    float2 uv = i.xz + w.xz + .5 + shift * i.y;
    float2 scale = 1.0 / float2(512, 1024);
    return lerp(CloudTex(uv * scale).a, CloudTex((uv + shift) * scale).a, w.y);
}

// Avoid subtracting two almost equal radii near the ground.
float Altitude(float3 p)
{
    float y = EarthRadius + p.y;
    float s = dot(p.xz, p.xz);
    return y < 0 ? sqrt(y * y + s) - EarthRadius : p.y + s / (sqrt(y * y + s) + y);
}

// Roots of t^2 + 2bt + c, using their product for the root near the camera.
float2 Shell(float3 d, float h)
{
    float b = dot(Eye, d) + EarthRadius * d.y;
    float c = (Eye.y - h) * (2 * EarthRadius + Eye.y + h) + dot(Eye.xz, Eye.xz);
    float det = b * b - c;
    if (det < 0)
        return float2(1e8, -1e8);
    float farRoot = abs(b) + sqrt(det);
    float nearRoot = c / max(farRoot, .00001);
    return b < 0 ? float2(nearRoot, farRoot) : -float2(farRoot, nearRoot);
}

float3 Space(float3 d)
{
    float solar = max(0, 1 - dot(d, Sun));
    float3 disk = float3(1, .91, .73) * (22 * (1 - smoothstep(.000010, .000016, solar))
                  + .15 / (1 + 2300 * solar));
    float2 p = d.xy * (234 / (1 + max(-.99, d.z)));
    float2 i = floor(p);
    float2 delta = frac(p) - .16 - .68 * float2(Hash(float3(i, 7)), Hash(float3(i, 26)));
    float lum = saturate((Hash(float3(i, 18)) - .924) * 13.16);
    float3 tint = lerp(float3(.54, .74, 1), float3(1, .78, .57), Hash(float3(i, 41)));
    float stars = exp(-116 * dot(delta, delta)) * (.08 + 1.9 * lum * lum) * lum;
    return disk + (tint * stars + float3(.0004, .0007, .002)) * smoothstep(9000, 46000, Eye.y);
}

// A spiral front, broken marine stratocumulus and small wind-sheared convection.
// Large-scale coverage is shared by the overhead shadows and the primary march.
float Coverage(float2 xz)
{
    float2 p = xz - float2(12, -3) * Wind * Time;
    float2 q = p - float2(-310000, 710000);
    float radius = length(q);
    float turn = 5.4 * exp(-radius / 218000);
    float2 warped = p - q + q * cos(turn) + float2(-q.y, q.x) * sin(turn);
    float2 front = WeatherMap(warped, 337000).rg;
    float4 cell = WeatherMap(warped + 73000 * (front - .5), 64000);
    float spiral = (1 - smoothstep(110000, 390000, radius)) * smoothstep(16000, 39000, radius);
    float sheet = .57 * front.r + .43 * cell.g + .27 * spiral;
    sheet -= .4 * (1 - smoothstep(15000, 29000, radius));
    float4 local = WeatherMap(p, 11900);
    float region = smoothstep(15000, 88000, length(p));
    float cover = lerp(.49, sheet, region) + .37 * (local.r - .5) + .12 * (local.b - .55);
    cover += .15 * exp(-abs(p.y + 20500 + .52 * p.x) / 3900);
    cover -= .16 * (1 - smoothstep(3000, 11000, length(p)));
    return cover + .36 * (Weather - .35);
}

float CloudDensity(float3 p, float h, float detail)
{
    float height = saturate((h - 1660) / 5410);
    float2 xz = p.xz - float2(.38, -.2) * h;
    float cover = Coverage(xz);
    float edge = cover - .435 - .29 * height * height - .09 * (1 - smoothstep(0, .13, height));
    if (edge < -.12)
        return 0;
    float4 tufts = WeatherMap(xz - float2(12, -3) * Wind * Time, 2580);
    float body = edge + .18 * (tufts.b - .57) + .17 * (tufts.g - .5);
    [branch] if (detail > 0 && body > -.10)
    {
        float3 q = float3(xz.x, h, xz.y) - float3(12, 0, -3) * Wind * Time;
        body += detail * (.18 * (Billow(q / 743) - .5) + .074 * (Billow(q / 198) - .5));
    }
    return saturate(body * 6.8) * smoothstep(0, .049, height) * (1 - smoothstep(.80, 1, height));
}

float CloudShadow(float3 worldPosition)
{
    if ((Flags & 8u) != 0)
        return 1;
    float h = Altitude(worldPosition);
    float3 p = worldPosition + Sun * (max(0, 3240 - h) / max(.14, Sun.y));
    float opacity = smoothstep(.438, .61, Coverage(p.xz - float2(.38, -.2) * 3240));
    return 1 - .67 * opacity * (1 - smoothstep(2180, 5950, h));
}

// Signed relief below the waterline gives a shallow shelf around each island.
// The central archipelago comes from the ray-traced mesh.
float Relief(float2 xz)
{
    float radius = length(xz);
    if (radius < 20200)
        return -820;
    float2 climate = WeatherMap(xz + 870000, 488000).rg;
    float2 p = xz + 117000 * (climate - .5);
    float2 continent = WeatherMap(p, 126000).rg;
    float4 hills = WeatherMap(xz + 22600 * (continent - .5), 17800);
    float2 ridges = WeatherMap(xz + 3400 * hills.rg, 5220).rg;
    float ridge = 1 - abs(ridges.r * 2 - 1);
    float shore = .58 * climate.r + .42 * continent.g - .504;
    shore = lerp(.028, shore, smoothstep(42000, 164000, radius));
    float elevation = shore + .47 * (hills.g - .5) + .19 * (ridges.g - .5);
    float mountains = saturate(3.6 * elevation) * ridge * ridge;
    return lerp(-820, clamp(9200 * elevation + 2020 * mountains, -2000, 4580),
                smoothstep(20200, 31800, radius));
}

// Match Alpine::Cell, Sample and Noise. The fine trees and their distant
// understory must keep the same openings as the forest pages decimate.
float GroveNoise(float2 p)
{
    uint2 i = asuint(int2(floor(p)));
    uint4 h = ((i.x + uint4(0, 1, 0, 1)) * 0x9e3779b1u) ^
              ((i.y + uint4(0, 0, 1, 1)) * 0xb5297a4du) ^ 0x85ebca6bu;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    float4 v = float4((h ^ (h >> 16)) >> 8) / 8388608.0 - 1;
    float2 f = smoothstep(0, 1, frac(p));
    float2 row = lerp(v.xz, v.yw, f.x);
    return lerp(row.x, row.y, f.y);
}

// Same signed margin as Alpine::CityEdge, in metres.
float CityEdge(float2 p)
{
    float2 margin = float2(1300, 1532.5) - abs(p + float2(180, 2507.5));
    float edge = min(min(margin.x, margin.y), .7071 * (margin.x + margin.y - 510));
    if (edge < -250) return edge;
    return edge + 165 * GroveNoise(p / float2(256, 206));
}

void SubalpineForest(float3 p, float footprint, inout float3 base, float3 n)
{
    if ((Flags & 2u) != 0 || p.y <= 3 || p.y >= 1150 || n.y <= .52)
        return;
    // Keep the harbour and the close trail clear. Fade in by world distance
    // independently of the resolution used for live playback or capture.
    float reach = smoothstep(95, 480, length(p - Eye)) * smoothstep(0, 130, -CityEdge(p.xz));
    if (reach <= 0)
        return;

    float grove = GroveNoise(p.xz / float2(86, 107));
    grove += .31 * GroveNoise(p.xz / float2(25, 31)) * (1 - smoothstep(6, 29, footprint));
    float4 stand = WeatherMap(p.xz, 103);
    float edge = stand.g - .5;
    float cover = saturate(.68 + grove + .87 * edge);
    cover *= smoothstep(3, 17, p.y) * (1 - smoothstep(825, 1150, p.y - 235 * edge));
    cover *= smoothstep(.52, .83, n.y) * reach;
    // A crown catches light on its sunward flank. Fade crowns into groups
    // before they become subpixel, retaining the larger clearings above.
    float crowns = 1 - smoothstep(.8, 5.4, footprint);
    float2 q = p.xz + 26 * (stand.rg - .5);
    float4 tuft = WeatherMap(q, 16);
    float slope = tuft.b - WeatherMap(q + 2.6 * Sun.xz, 16).b;
    float tip = (tuft.b - .61 + slope * .84) * crowns;
    float groups = (stand.b - .61) * (1 - smoothstep(6, 34, footprint));
    float3 pine = lerp(float3(.009, .027, .021), float3(.058, .112, .038),
                       saturate(.43 + 1.35 * (stand.r - .5) + 1.3 * tip + .63 * groups));
    pine *= clamp(.93 + 1.05 * tip + .68 * groups, .45, 1.45);
    base = lerp(base, pine, .91 * cover);
}

// One atlas gather per horizontal slice yields both the noise and the
// analytic slope. This keeps relief lighting stable across ray hit edges,
// where screen-space derivatives would span unrelated surfaces.
float4 RockField(float3 p)
{
    float3 i = floor(p), f = frac(p), w = f * f * (3 - 2 * f);
    float2 scale = 1.0 / float2(512, 1024);
    float2 shift = float2(37, 119);
    float2 uv = i.xz + 1 + i.y * shift;
    // Gather order is lower left, lower right, upper right, upper left.
    float4 a = Field.GatherAlpha(WrapSampler, uv * scale).wzxy;
    float4 b = Field.GatherAlpha(WrapSampler, (uv + shift) * scale).wzxy;
    float4 v = lerp(a, b, w.y);
    float2 rows = lerp(v.xz, v.yw, w.x);
    float4 dy = b - a;
    float2 yRows = lerp(dy.xz, dy.yw, w.x);
    float3 grad = float3(lerp(v.y - v.x, v.w - v.z, w.z), lerp(yRows.x, yRows.y, w.z), rows.y - rows.x);
    return float4(grad * (6 * f * (1 - f)), lerp(rows.x, rows.y, w.z) - .5);
}

// Eroded channels, intersecting joints and loose scree on the mesh and
// outer height field. All bands use stationary world coordinates in metres.
void AlpineSurface(float3 p, float3 up, float footprint, inout float3 base, inout float3 n)
{
    float slope = saturate(dot(n, up));
    float4 lod = 1 - smoothstep(float4(24, 7, 2, .6), float4(110, 36, 13, 4), footprint);
    float2 fold = (WeatherMap(p.xz + p.y * float2(.17, -.23), 474).rg - .5)
                  * (1 - smoothstep(90, 450, footprint));
    float3 q = p + float3(fold.x, fold.x - fold.y, fold.y) * 104;
    float4 cut = RockField(q / float3(103, 281, 103));
    // Rotate the narrower joints off the first lattice, then rotate their
    // gradients back into world space before perturbing the shading normal.
    float2 across = float2(.8 * q.x - .6 * q.z, .6 * q.x + .8 * q.z);
    float4 joint = RockField(float3(across.x, q.y, across.y) / float3(34, 78, 34));
    joint.xz = float2(.8 * joint.x + .6 * joint.z, -.6 * joint.x + .8 * joint.z);
    float3 bed = q + float3(.31, 0, -.18) * p.y;
    bed.y += dot(p.xz, float2(.29, -.16)) + 9 * joint.w;
    float4 seam = RockField(bed / float3(21, 12, 23));
    float grit = 0;
    [branch] if (lod.w > 0)
        grit = (Billow(q * .153 + seam.w) - .5) * lod.w;

    float crack = joint.w + .23 * seam.w * lod.z;
    float channel = (1 - smoothstep(.01, .17, abs(cut.w + .31 * crack * lod.y))) * lod.x;
    float split = (1 - smoothstep(.012, .10, abs(crack))) * lod.y;
    float ledge = seam.w * lod.z + .45 * grit;
    float face = slope + .27 * joint.w * lod.y + .16 * ledge;
    float cliff = 1 - smoothstep(.49, .85, face);
    float rock = max(cliff, smoothstep(745, 1240, p.y + 430 * fold.y + 146 * ledge));
    float talus = smoothstep(.51, .84, face) * (1 - smoothstep(1010, 1520, p.y));
    float3 stone = lerp(float3(.078, .085, .097), float3(.29, .243, .19),
                        saturate(.46 + 1.94 * fold.x + .82 * cut.w * lod.x));
    stone = lerp(stone, float3(.22, .176, .129), talus * .61);
    stone *= clamp(1.11 - .47 * channel - .33 * split + .83 * ledge + .72 * grit, .26, 1.69);

    // Snow-filled couloirs descend below the main snowline. Exposed ribs
    // shed their snow even above it. Smooth both boundaries at distance.
    float shelter = channel + .42 * split;
    float deposit = p.y + 415 * fold.y + 302 * shelter - 158 * dot(n, Sun) - 535 * (1 - face);
    float edge = 58 + min(120, 3 * footprint);
    float snow = smoothstep(1430 - edge, 1430 + edge, deposit) * smoothstep(.34, .71, face + .24 * shelter);
    float3 ice = float3(.79, .845, .91) * (1 - .16 * channel + .13 * ledge);
    base = lerp(lerp(base, stone, rock), ice, snow);

    float3 relief = cut.xyz * float3(1, .37, 1) * (lod.x * .65 * clamp(9 * cut.w, -1, 1));
    relief += joint.xyz * float3(1, .44, 1) * (lod.y * .54 * clamp(13 * crack, -1, 1));
    relief += seam.xyz * float3(.25, .42, .23) * lod.z;
    relief *= rock * (1 - .73 * snow) * (1 - .43 * talus);
    n = normalize(n - (relief - n * dot(n, relief)));
}

float WaterFresnel(float cosine)
{
    // Unpolarized air-water interface, n = 1.333.
    return .0204 + .9796 * pow(1 - saturate(cosine), 5);
}

float3 Planet(float3 d, out float hitDistance)
{
    float2 sea = Shell(d, 0);
    float2 peaks = Shell(d, 4600);
    float floorT = sea.x > 0 && sea.y >= sea.x ? sea.x : 1e8;
    float t = max(peaks.x, max(0, 20200 - length(Eye.xz)));
    float endT = min(peaks.y, floorT);
    float previous = t;
    hitDistance = floorT;
    // March only the thin terrain envelope. At grazing angles the atmosphere
    // conceals distant slopes, so the sample spacing can widen with distance.
    [loop] for (int k = 0; k < 42 && t <= endT; ++k)
    {
        float3 p = Eye + t * d;
        float gap = Altitude(p) - Relief(p.xz);
        if (gap <= 0)
        {
            [unroll] for (int j = 0; j < 4; ++j)
            {
                float middle = (t + previous) * .5;
                float3 samplePos = Eye + middle * d;
                if (Altitude(samplePos) > Relief(samplePos.xz))
                    previous = middle;
                else
                    t = middle;
            }
            hitDistance = t;
            break;
        }
        if (t == endT)
            break;
        previous = t;
        t = min(endT, t + max(320 + t * .0023, gap * .84));
    }
    if (hitDistance == 1e8)
        return Space(d);

    float3 pos = Eye + d * hitDistance;
    float3 up = normalize(pos + float3(0, EarthRadius, 0));
    float h = Relief(pos.xz);
    float lit = CloudShadow(pos);
    float4 detail = WeatherMap(pos.xz, 3260);
    if (h <= 0)
    {
        float shelf = smoothstep(-525, 8, h + (detail.g - .5) * 118);
        float3 ocean = lerp(float3(.004, .031, .058), float3(.018, .175, .159), shelf);
        float cosine = saturate(dot(-d, up));
        float3 reflected = reflect(d, up);
        float glint = saturate(dot(reflected, Sun));
        float3 sky = lerp(float3(.27, .51, .85), float3(.93, 1.07, 1.23), pow(1 - cosine, 3));
        float3 surface = lerp(ocean * (.58 + .75 * lit), sky, WaterFresnel(cosine));
        return surface + float3(1, .82, .55) * lit *
               (1.65 * pow(glint, 148) + .14 * pow(glint, 18)) * (.57 + .74 * detail.b);
    }
    float stepSize = clamp(hitDistance * .001, 65, 1750);
    float dx = Relief(pos.xz + float2(stepSize, 0)) - h;
    float dz = Relief(pos.xz + float2(0, stepSize)) - h;
    float3 n = normalize(up - float3(dx, 0, dz) / stepSize);
    float3 land = lerp(float3(.022, .065, .045), float3(.092, .142, .055), detail.r);
    float footprint = hitDistance * (2 * TanHalf / Resolution.y);
    AlpineSurface(float3(pos.x, h, pos.z), up, footprint, land, n);
    float beach = 1 - smoothstep(2, 33, h + 22 * (detail.r - .5));
    land = lerp(land, float3(.31, .26, .18), beach);
    return land * (float3(.24, .34, .48) + float3(2.4, 2.02, 1.56) * saturate(dot(n, Sun)) * lit);
}

// Approximate the two exponential density columns on one side of the
// ray's closest approach. The spherical curvature term keeps tangents finite.
float2 AirColumn(float span, float mu)
{
    float2 scale = float2(8060, 1480);
    float2 rate = .5 * mu + sqrt(.25 * mu * mu + .63662 * scale / EarthRadius);
    float2 depth = scale / rate;
    float2 x = span / depth;
    return depth * (1 - exp(-x * (1 + .50 * x * (1 - mu / rate))));
}

float3 Air(float3 d, float t, float3 surface)
{
    if ((Flags & 16u) != 0)
        return surface;
    float2 path = Shell(d, 85000);
    float lo = max(0, path.x), hi = min(t, path.y);
    if (hi <= lo)
        return surface;
    float center = -(dot(Eye, d) + EarthRadius * d.y);
    float nearest = clamp(center, lo, hi);
    float3 p = Eye + nearest * d;
    float h = max(0, Altitude(p));
    float mu = saturate(abs(center - nearest) / (EarthRadius + h));
    float2 column = (AirColumn(nearest - lo, mu) + AirColumn(hi - nearest, mu))
                  * exp(-h / float2(8060, 1480));
    float3 rayleigh = column.x * float3(5.8e-6, 13.5e-6, 33.1e-6);
    float3 mie = column.y * (6.6e-6 + 7e-6 * Weather) * float3(1, .94, .88);
    float3 total = rayleigh + mie;
    float3 transmittance = exp(-total);
    float cosSun = clamp(dot(d, Sun), -1, 1);
    float phase = .88 + .52 * cosSun * cosSun;
    float halo = .24 / pow(max(.046, 1.53 - 1.46 * cosSun), 1.5);
    float orbit = smoothstep(10000, 88000, Eye.y);
    float3 blue = lerp(float3(1.44, 1.59, 1.72), float3(.42, .78, 1.45), orbit);
    float3 haze = float3(1.32, 1.01, .64) * (1.18 + 2.3 * halo);
    float3 source = (rayleigh * blue * phase + mie * haze) / max(total, 1e-7);
    return surface * transmittance + source * (1 - transmittance);
}

// Beer-Lambert integration of the cloud deck. The camera can be above, inside
// or below it. Skip the hollow core of the shell, preserving both visible arcs.
float3 Atmosphere(float3 d, float hitDistance, float3 surface, float jitter)
{
    float3 background = Air(d, hitDistance, surface);
    if ((Flags & 8u) != 0)
        return background;

    float2 top = Shell(d, 7070);
    float start = max(0, top.x), end = min(hitDistance, top.y);
    if (end <= start)
        return background;
    float2 base = clamp(Shell(d, 1660), start, end);
    float gap = max(0, base.y - base.x);
    float span = end - start - gap;
    if (span <= 0)
        return background;

    float nearDeck = 1 - smoothstep(18000, 85000, start + gap * (base.x == start ? 1 : 0));
    float forward = saturate(dot(d, Sun));
    float silver = 1.87 * pow(forward, 12) + 6.4 * pow(forward, 110);
    float3 sunshine = float3(1, .874, .687);
    float curvature = .92 * nearDeck * smoothstep(13500, 58500, span);
    int count = (int)lerp(12, 38, nearDeck);
    float3 scattered = 0;
    float distanceMoment = 0, transmittance = 1;
    float last = 0;
    [loop] for (int k = 0; k < count; ++k)
    {
        float f = (k + 1.0) / count;
        float next = span * f * (1 + curvature * (f - 1));
        float stepSize = next - last;
        float t = start + lerp(last, next, frac(jitter + .618034 * k));
        last = next;
        t += (t >= base.x ? gap : 0);
        float3 p = Eye + d * t;
        float h = Altitude(p);
        float detail = 1 - smoothstep(16800, 59000, t);
        float density = CloudDensity(p, h, detail);
        if (density < .002)
            continue;

        float sunY = dot(Sun, normalize(p + float3(0, EarthRadius, 0)));
        float first = CloudDensity(p + Sun * 416, h + sunY * 416, 0);
        float second = CloudDensity(p + Sun * 1720, h + sunY * 1720, 0);
        float tau = .54 * density + 1.94 * first + 3.16 * second;
        float height = saturate((h - 1660) / 5410);
        float3 skylight = lerp(float3(.16, .245, .36), float3(.77, .95, 1.24), height);
        float3 direct = sunshine * ((1.69 + silver) * exp(-tau) + .53 * exp(-.35 * tau));
        float alpha = 1 - exp(-.00203 * density * stepSize);
        float weight = transmittance * alpha;
        scattered += weight * (skylight + direct);
        distanceMoment += weight * t;
        transmittance *= 1 - alpha;
        if (transmittance < .008)
            break;
    }

    // Apply haze only between the eye and each contributing layer. A cloud
    // above the horizon must not inherit the full air column to the ground.
    float opacity = 1 - transmittance;
    if (opacity < .0001)
        return background;
    float3 clouds = Air(d, distanceMoment / opacity, scattered / opacity);
    return lerp(background, clouds, opacity);
}

// Ocean reflections use the same weather and air columns with a thin-cloud
// approximation. Avoid a second full march for every pixel of the bay.
float3 SkyReflection(float3 d)
{
    float3 sky = Air(d, 1e8, Space(d));
    if ((Flags & 8u) != 0)
        return sky;
    float2 deck = Shell(d, 3240);
    float t = deck.x > 0 ? deck.x : deck.y;
    if (t <= 0 || t >= 1e8)
        return sky;
    float density = CloudDensity(Eye + t * d, 3240, 0);
    float3 reflected = Air(d, t, float3(.82, .88, .95));
    return lerp(sky, reflected, .91 * smoothstep(.03, .65, density));
}
