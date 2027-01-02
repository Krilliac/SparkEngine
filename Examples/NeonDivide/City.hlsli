#ifndef NEON_DIVIDE_CITY
#define NEON_DIVIDE_CITY

// Radiance at a hit, in linear RGB. Ray queries can come from the road as well
// as the camera, so estimate a pixel footprint in metres without derivatives.
float CityInk(float d, float aa)
{
    return saturate(.5 - d / aa);
}

float CityBand(float d, float radius, float aa)
{
    return CityInk(abs(d) - radius, aa) - CityInk(abs(d) + radius, aa);
}

float CityBox(float2 p, float2 extent)
{
    float2 d = abs(p) - extent;
    return max(d.x, d.y);
}

float3 CityNeon(float key)
{
    if (key < .33) return lerp(float3(.005,.21,1), float3(.018,1,.87), key * 3);
    if (key < .78) return lerp(float3(.42,.018,1), float3(1,.006,.16), (key - .33) * 2.22);
    return lerp(float3(1,.034,.014), float3(1,.52,.064), (key - .78) * 4.54);
}

// Four-letter lightboxes. Each character is a set of continuous strokes, so
// even a close flyby needs no font atlas. Coordinates are local, +Y up.
float CityLetter(float2 p, uint word, uint slot)
{
    // Upper/lower left, upper/lower right, cap, crossbar, base, spine.
    const uint L = 3, R = 12, T = 16, M = 32, B = 64, I = 128;
    const uint O = L | R | T | B, E = L | T | M | B, H = L | R | M, S = 1 | 8 | T | M | B;
    const uint N = L | R | 256, V = 512, A = 1024 | M, K = L | 2048, D = O | 4096;
    const uint P = L | 4 | T | M, X = 256 | 8192;
    uint4 letters = uint4(N, E, O, N);
    if (word == 1) letters = uint4(E, L | T | B, H, O);       // ECHO
    if (word == 2) letters = uint4(N, O, V, A);               // NOVA
    if (word == 3) letters = uint4(H, A, L | B, O);           // HALO
    if (word == 4) letters = uint4(V, O, L | B, T | I);       // VOLT
    if (word == 5) letters = uint4(L | R | B, N, I, T | I);  // UNIT
    if (word == 6) letters = uint4(T | I, I, D, E);           // TIDE
    if (word == 7) letters = uint4(A, P, E, X);               // APEX
    if (word == 8) letters = uint4(S, I, L | B, K);           // SILK
    if (word == 9) letters = uint4(L | B, L | R | B, N, A);  // LUNA
    uint g = letters[slot];

    float2 q = abs(p);
    float d = 1;
    if (g & (p.y > 0 ? 1u : 2u)) d = min(d, max(abs(p.x + .29), q.y - .43));
    if (g & (p.y > 0 ? 4u : 8u)) d = min(d, max(abs(p.x - .29), q.y - .43));
    if (g & T) d = min(d, max(abs(p.y - .43), q.x - .29));
    if (g & B) d = min(d, max(abs(p.y + .43), q.x - .29));
    if (g & M) d = min(d, max(abs(p.y), q.x - ((g & 1024) ? .15 : .29)));
    if (g & I) d = min(d, max(q.x, q.y - .43));
    if (g & 256) d = min(d, max(abs(.83 * p.x + .56 * p.y), q.y - .43));
    if (g & 8192) d = min(d, max(abs(.83 * p.x - .56 * p.y), q.y - .43));
    if (g & 1536) d = min(d, max(abs(q.x - .145 + ((g & 512) ? -.337 : .337) * p.y), q.y - .43));
    if (g & 2048) d = min(d, max(abs(.61 * (p.x + .29) - .79 * q.y), max(q.y - .43, p.x - .29)));
    // Chamfer the continuous loops. A D keeps the square spine.
    float arc = max(max(q.x - .29, q.y - .43), (q.x + q.y - .606) * .707);
    if (g == O || (g == D && p.x > 0)) d = abs(arc);
    return d;
}

float3 CityDisplay(float2 pt, float2 size, float key, float3 neon, float aa, bool vertical)
{
    float2 uv = pt / size + .5;
    float edge = -CityBox(pt, .5 * size);
    float t = Time + 17 * key;
    float along = vertical ? 1 - uv.y : uv.x;
    float crawl = frac(along - t * .28);
    float glow = exp2(-10 * crawl);
    float3 bg = float3(.008,.01,.024) + neon * (.04 + .14 * glow);
    bg += (neon + .05) * (1.15 + 4 * glow) * CityBand(edge - .11, .036, aa);
    // A moving, slit-scan eclipse above the letters on vertical blades.
    float2 logo = (pt - float2(0, .378 * size.y)) / size.x;
    if (vertical && uv.y > .77)
    {
        float disk = CityInk(length(logo) - .317, aa / size.x);
        float shadow = CityInk(length(logo + float2(.18 * sin(.7 * t), .098)) - .244, aa / size.x);
        float slits = CityBand(frac(logo.y * 12 + t * .45) - .5, .35, 12 * aa / size.x);
        return bg + (neon * 4 + float3(.55,.15,.12)) * disk * (1 - shadow) * (.26 + .74 * slits);
    }

    float4 span = vertical ? float4(.18,.82,.052,.768) : float4(.065,.935,.18,.82);
    float2 cell = (uv - span.xz) / (span.yw - span.xz);
    float index = (vertical ? 1 - cell.y : cell.x) * 4;
    uint slot = (uint)clamp(floor(index), 0., 3.);
    float2 glyph = vertical ? float2(cell.x - .5, slot + .5 - index) : float2(index - slot - .5, cell.y - .5);
    glyph.x -= .105 * glyph.y * step(.5, key);
    float width = min(size.x * (vertical ? .64 : .2175), size.y * (vertical ? .179 : .64));
    float dist = CityLetter(glyph, (uint)(key * 10), slot);
    float stroke = CityInk(dist - .078, aa / width);
    float aura = exp2(-max(dist - .078, 0.) * 13.);
    float3 ink = (neon + .077) * (3.35 + 3.8 * glow);
    if (key > .82) return lerp(bg + (neon + .021) * 1.42, bg * .17, stroke);
    return bg + ink * (stroke + .105 * aura);
}

// The window surface clips a one-room box. Intersect the back, side and
// horizontal planes analytically. Sills, partitions, and strip lights behind
// the glass move relative to the mullions, including in a reflected ray.
float3 CityInterior(float2 uv, float3 ray, float key, float3 lamp, float aa, bool store)
{
    float2 slope = ray.xy / max(.075, ray.z) * (store ? .67 : .86);
    float2 wallT = abs((step(0., slope) - uv) / max(abs(slope), .0001));
    float depth = min(1., min(wallT.x, wallT.y));
    float2 hit = uv + slope * depth;
    float2 wall = float2(depth < 1 ? depth : hit.x, hit.y);
    bool ceiling = wallT.y < min(wallT.x, 1.) && slope.y > 0;
    float3 result = lamp * (.12 + .34 * depth) * (.4 + .6 * hit.y);
    if (ceiling)
    {
        float bulb = CityBand(frac(depth * 2) - .55, .048, 2 * aa) * CityInk(abs(hit.x - .5) - .34, aa);
        result = lamp * (.42 + 3.4 * bulb);
    }
    else
    {
        float display = CityInk(CityBox(wall - float2(.52,.57), float2(.27,.19)), aa);
        result *= 1 - .74 * CityInk(wall.y - (.15 + .22 * key), aa);
        result += display * lamp.bgr * (.14 + .7 * key);
        if (store)
        {
            float2 rack = wall * float2(12, 4);
            float product = Hash2(floor(rack) + key);
            result *= .55 + .98 * product;
            result += lamp * CityBand(frac(rack.y) - .1, .055, aa * 4) * .87;
        }
    }

    if (!store)
    {
        float slat = CityBand(frac(uv.y * 13) - .5, .28, 13 * aa);
        result *= 1 - .85 * slat * CityInk(1 - uv.y - max(0., 1.3 * key - .54), aa);
    }
    return result;
}

float3 CityShop(float2 face, float width, float3 ray, float seed, float aa)
{
    float count = floor(.5 + width * .175);
    float bay = width / count;
    float u = (face.x + .5 * width) / bay;
    float key = Hash(seed + floor(u));
    float3 neon = CityNeon(key);
    float x = (frac(u) - .5) * bay, y = face.y;
    if (y > 3.73 && (Flags & 1u) == 0)
        return CityDisplay(float2(x, y - 4.65), float2(bay, 1.84), key, neon, aa, false);

    float2 pane = float2(x / bay + .5, (y - .22) / 3.14);
    float3 lamp = lerp(float3(1,.48,.18), float3(.31,.81,1), step(.65, key));
    float3 room = CityInterior(saturate(pane), ray, key, lamp * (1.1 + key), aa * .26, true);
    float door = CityBand(abs(x) - .86, .045, aa) + CityBand(x, .028, aa);
    float opening = CityInk(CityBox(float2(x, y - 1.79), float2(.5 * bay - .25, 1.57)), aa);
    float3 glass = room * (1 - saturate(door)) + neon * (.09 + .26 * (1 - ray.z));
    float3 shop = lerp(float3(.025,.032,.052), glass, opening);
    shop += CityBand(abs(x) - .126, .023, aa) * CityInk(abs(y - 1.25) - .39, aa) * .74;
    shop += (neon + .14) * (3 * CityBand(y - 3.53, .068, aa) + CityBand(y - .14, .043, aa));
    return shop;
}

float3 CityRoof(float2 pos, float2 size, float3 neon, float aa)
{
    float edge = -CityBox(pos, size * .5);
    float2 tile = frac(pos * .48) - .5;
    float seam = CityBand(.5 - max(abs(tile.x), abs(tile.y)), .014, .48 * aa);
    float3 base = float3(.032,.057,.103) * (1 - .64 * seam);
    base += neon * (1.8 * CityBand(edge - .36, .073, aa) + .51 * CityBand(edge - .67, .031, aa));
    float2 hub = abs(pos) - size * .239;
    float r = length(hub);
    if (r < 2.8)
    {
        float rotor = atan2(hub.y, hub.x + .0001) * 1.27324 + r * .22 + Time * .7;
        base *= .16 + .62 * CityBand(frac(rotor) - .5, .19, aa);
        base += (neon + .029) * (CityBand(r - 2.48, .055, aa) + CityBand(r - .45, .074, aa));
        base *= 1 - .86 * CityBand(frac(hub.x * 3) - .5, .083, aa * 3);
    }
    float beacon = CityInk(length(abs(pos) - size * .5 + .77) - .22, aa);
    return base + float3(8,.08,.023) * beacon * (.15 + .85 * smoothstep(.65, .9, sin(Time * 4)));
}

float3 CityFacade(float3 p, float3 n, float4 rect, float height, float seed, float3 rd)
{
    float2 size = rect.zw - rect.xy;
    float2 pos = p.xz - (rect.xy + rect.zw) * .5;
    float aa = clamp(length(p - Eye) / Resolution.y, .002, .44);
    float style = Hash(seed + .19);
    float3 neon = CityNeon(Hash(seed + 11));
    if (abs(n.y) > .5) return CityRoof(pos, size, neon, aa);

    float2 tangent = float2(-n.z, n.x);
    float3 ray = float3(dot(rd.xz, tangent), rd.y, abs(dot(n, rd)));
    float width = dot(size, abs(tangent));
    float2 face = float2(dot(pos, tangent), p.y);
    float edge = .5 * width - abs(face.x);
    float level = p.y - 5.57;
    float top = height - p.y;
    seed += 5 * n.x + 13 * n.z;
    if (level < 0) return CityShop(face, width, ray, seed, aa);

    // One blade or marquee per advertising level. The empty bays between
    // marquees let the windows read even when several towers overlap.
    if ((Flags & 1u) == 0 && top > 1)
    {
        float band = floor(level / 32);
        float key = Hash(seed + band * 17);
        float phase = Hash(seed + band * 17 + 6);
        bool blade = phase < .45;
        float h = min(26., height - 7.57 - 32 * band);
        float2 panel = blade ? float2(.223 * width, h) : float2(width * .81, min(h, width * .38));
        float lateral = (phase < .225 ? -.306 : .306) * width;
        float2 local = float2(face.x - (blade ? lateral : 0), level - band * 32 - panel.y * .5 - 1);
        if (phase < .81 && h > (blade ? 14 : 5) && CityBox(local, .5 * panel) < 0)
            return CityDisplay(local, panel, key, CityNeon(key), aa, blade);
    }

    float pitch = lerp(2., 4.1, style);
    float2 repeat = round(float2(width / pitch, (height - 7.57) / (3.15 + style)));
    float2 grid = float2(face.x / width + .5, level / (height - 7.57)) * repeat;
    float2 id = floor(grid), uv = frac(grid);
    float row = Hash(seed + id.y);
    float unitKey = Hash2(id + seed);
    float service = step(.91, row);
    float lit = smoothstep(.31, .44, unitKey * .63 + row * .37);
    float3 lamp = lerp(float3(1,.537,.253), float3(.195,.59,1), step(.45, frac(row + style)));
    lamp = lerp(lamp, neon, step(.79, row) * .82) * (.34 + 1.12 * unitKey);
    float3 metal = float3(.014,.026,.059) * (.43 + .63 * style + .29 * n.x);
    float3 glass = metal * (.4 + 1.9 * (1 - ray.z)) + .045 * neon * row;
    float2 pane = float2(.463 - .079 * step(.64, style), .403 - .09 * step(.34, style));
    float2 coord = (uv - .5) / (2 * pane) + .5;
    float frame = CityInk(CityBox(uv - .5, pane), aa / pitch);
    if (lit > 0 && frame > 0 && service < .5)
    {
        float3 room = lamp * .26;
        if (aa < .24)
            room = lerp(CityInterior(saturate(coord), ray, unitKey, lamp, aa / pitch, false),
                        room, smoothstep(.095, .24, aa));
        glass += room * lit;
    }
    float bars = CityBand(uv.x - .5, .012, aa / pitch);
    float3 wall = lerp(metal, glass, frame * (1 - bars * .84));
    wall += CityBand(uv.y - (.5 - pane.y), .014, aa / pitch) * (.051 + .14 * row) * lamp;
    if (service > .5)
    {
        float louver = CityBand(frac(uv.y * 11) - .5, .18, aa * 3);
        wall = metal * (.4 + louver) + neon * CityBand(uv.y - .82, .033, aa / pitch) * 1.41;
    }

    // Recessed columns on broad-window buildings, banded mechanical crowns,
    // and paired corner markers catch the silhouette in the high pass.
    float post = min(edge, style > .53 ? abs(frac(grid.x / 3 + .5) - .5) * 3 * pitch : width);
    float3 casing = metal * (.48 + .86 * CityBand(post - .19, .075, aa));
    wall = lerp(wall, casing, CityInk(post - .34, aa));
    wall += neon * CityBand(edge - .29, .056, aa) * (style < .4 ? .17 : 1.24);
    if (top < 2)
    {
        float slats = CityBand(frac(face.x * 2.4) - .5, .21, aa * 2.4);
        wall = metal * (.4 + slats) + neon * (2.85 * CityBand(top - .22, .078, aa)
                                          + .85 * CityBand(top - .54, .04, aa));
    }
    return wall;
}

float3 CityRoad(float3 p, float3 rd)
{
    float aa = clamp(length(p - Eye) / Resolution.y, .001, .55);
    float az = min(1.6, aa / max(.024, abs(rd.y)));
    float x = abs(p.x);
    float crossing = abs(frac(p.z / 72 + .5) - .5) * 72;
    float grain = Noise(p.xz * float2(28, 13));
    float rain = Noise(p.xz * float2(.73, .39)) + .28 * Noise(p.xz * 4);
    float wet = smoothstep(.52, .81, rain);
    float3 asphalt = float3(.016,.024,.048) * (.58 + .65 * grain) * (1 - .48 * wet);
    float3 glint = lerp(float3(.16,.031,.14), float3(.022,.114,.18), step(0., p.x));
    asphalt += glint * (.17 + .83 * wet) * saturate(x * .096) * (.66 + .33 * grain);
    if (x > 9.55 && crossing > 4.15)
    {
        float2 slab = abs(frac(p.xz / float2(.84, 1.76)) - .5);
        float joint = CityBand(.5 - max(slab.x, slab.y), .015, aa);
        float3 stone = asphalt * (1.43 - .7 * joint);
        stone += CityBand(x - 9.66, .088, aa) * .18;
        float curb = CityBand(x - 9.94, .054, aa);
        float gap = CityInk(abs(frac(p.z / 4) - .5) - .424, az * .25);
        return stone + glint * 8 * curb * gap;
    }
    float lane = x - 4.9;
    float dashed = CityBand(lane, .09, aa) * CityBand(frac(p.z / 7) - .5, .21, az / 7);
    float stud = CityBand(lane, .062, aa) * CityBand(frac(p.z / 7 + .5) - .5, .014, az / 7);
    float white = dashed + CityBand(x - 8.86, .079, aa);
    float3 paint = float3(.49,.65,.81);
    float2 arrow = float2(abs(abs(lane) - 2.1), sign(p.x) * (frac(p.z / 72 + .5) - .5) * 72 + 14);
    float head = max(abs(arrow.y + 2.14 * arrow.x - 1.69) - .36, arrow.x - .66);
    float shaft = CityBox(arrow + float2(0,.42), float2(.107,1.78));
    white += CityInk(min(head, shaft), min(aa * 2, .35));
    float median = CityBand(x - .19, .063, aa);
    float3 markings = paint * white + float3(1,.41,.045) * median;
    float zebra = CityBand(crossing - 5.85, 1.35, az) * CityBand(frac(p.x / 1.18) - .5, .245, aa / 1.18);
    markings *= 1 - CityInk(crossing - 8.55, az);
    markings += (zebra + CityBand(crossing - 8.12, .153, az)) * paint * CityInk(x - 9.3, aa);
    float wear = smoothstep(.17, .48, grain + .11 * wet);
    float tire = CityBand(abs(abs(lane) - 2.1) - .78, .19, aa);
    asphalt *= 1 - .21 * tire;
    return asphalt + markings * (.45 + .32 * rain) * wear + float3(.36,1.95,3) * stud;
}

// Two ranges of distant towers beyond the streamed geometry. Angular
// coordinates keep the skyline fixed as the camera turns across the avenue.
float3 CitySky(float3 rd)
{
    float elevation = max(rd.y, 0.);
    float angle = atan2(rd.x, rd.z + .00001);
    float2 skyUV = float2(angle * 2 + Time * .003, elevation * 8);
    float cloud = Noise(skyUV) * .56 + Noise(skyUV * 2.81) * .29 + Noise(skyUV * 7.14) * .15;
    float3 horizon = lerp(float3(.09,.2,.42), float3(.46,.093,.28), Noise(rd.xz * 5.36));
    float3 sky = lerp(float3(.007,.013,.049), horizon, exp2(-8 * elevation) * (.58 + .65 * cloud));
    sky += float3(.054,.063,.134) * smoothstep(.37, .88, cloud);
    float3 moon = normalize(float3(-.042,.285,1));
    float radius = length(rd - moon);
    float disk = CityInk(radius - .045, 1.3 / Resolution.y);
    float3 light = float3(.47,.81,1);
    sky += light * (exp2(-10 * radius) * .22 + exp2(-33 * radius) * 1.4);
    if (disk > 0)
    {
        float terrain = .52 + .3 * Noise(rd.xy * 79) + .18 * Noise(rd.xy * 179);
        sky += light * 3.4 * disk * terrain;
    }
    sky *= 1 - .62 * smoothstep(.51,.84,cloud);
    if (rd.y < .23)
    {
        [unroll] for (int layer = 0; layer < 2; ++layer)
        {
            float u = angle * (layer == 0 ? 58 : 34) + .37;
            float key = Hash(floor(u) + layer * 89);
            float x = abs(frac(u) - .5);
            float top = .035 + key * key * (.157 - .06 * layer) + .021 * step(x, .21);
            float mask = CityInk(rd.y - top, 1.3 / Resolution.y) * step(x, .43);
            float block = Hash2(floor(float2(u * 7, rd.y * 314)));
            float3 lights = step(.83, block) * float3(.22,.18,.1);
            lights += CityBand(rd.y - top + .003, .00089, 1.4 / Resolution.y) * CityNeon(key);
            sky = lerp(sky, horizon * (.46 - layer * .18) + lights, mask);
        }
    }
    return sky;
}

#endif
