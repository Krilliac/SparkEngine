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
        float shelf = smoothstep(-730, 15, h + (detail.g - .5) * 160);
        float3 ocean = lerp(float3(.008, .038, .085), float3(.025, .21, .22), shelf);
        float glint = saturate(dot(reflect(d, up), Sun));
        return ocean * (.55 + .77 * lit) + float3(1, .82, .55) * lit *
               (1.9 * pow(glint, 154) + .19 * pow(glint, 17)) * (.48 + detail.b);
    }
    float stepSize = clamp(hitDistance * .001, 65, 1750);
    float dx = Relief(pos.xz + float2(stepSize, 0)) - h;
    float dz = Relief(pos.xz + float2(0, stepSize)) - h;
    float3 n = normalize(up - float3(dx, 0, dz) / stepSize);
    float slope = saturate(dot(n, up));
    float3 forest = lerp(float3(.026, .073, .048), float3(.11, .19, .061), detail.r);
    float3 rock = float3(.21, .18, .15) * (.57 + detail.g);
    float3 land = lerp(forest, rock, smoothstep(810, 1520, h + (1 - slope) * 1670));
    float snow = smoothstep(1690, 2090, h + (detail.g - .5) * 860 - 1260 * (1 - slope));
    land = lerp(land, float3(.82, .88, .96), snow);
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
