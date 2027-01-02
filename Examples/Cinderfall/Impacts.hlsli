#ifndef CINDERFALL_IMPACTS_HLSLI
#define CINDERFALL_IMPACTS_HLSLI

// A thin, flaring sheet expelled around the penetrating stone. Intersect
// both sides analytically so the back lip shows through a torn foreground.
void impactCrown(float3 ro, float3 rd, float3 contact, float size, float phase, float drive, float bulk,
                 float seed, int fingers, inout float depth, inout float3 color)
{
    float spread = 0.23 + (0.79 + 0.49 * bulk) * phase;
    float flare = 0.28 + 0.19 * drive;
    float lift = (0.63 + 0.58 * drive + 0.26 * bulk) * 4.0 * phase * (1.0 - phase);
    // Shear the silhouette toward the main spray direction while keeping
    // the foot of the sheet anchored at the impact point.
    float2 axis = rot(float2(1.0, 0.0), TAU * seed);
    float2 lean = axis * (0.18 + 0.18 * drive);
    // Center the quadratic at closest approach to retain precision on small, distant crowns.
    float mid = dot(contact - ro, rd);
    float3 p = (ro - contact + rd * mid) / size;
    p.xz -= lean * p.y;
    float3 ray = rd - float3(lean.x, 0.0, lean.y) * rd.y;
    float r = spread + flare * p.y;
    float dr = flare * rd.y;
    float a = dot(ray.xz, ray.xz) - dr * dr;
    float b = dot(ray.xz, p.xz) - r * dr;
    float c = dot(p.xz, p.xz) - r * r;
    float det = b * b - a * c;
    if (det <= 0.0 || abs(a) < 0.00001)
        return;

    float2 roots = -b / a + float2(-1.0, 1.0) * (sqrt(det) / abs(a));
    [loop]
    for (int side = 0; side < 2; ++side)
    {
        float d = mid + roots[side] * size;
        if (d < 0.035 || d >= depth)
            continue;
        float3 q = p + ray * roots[side];
        if (q.y < -0.18 || q.y > 1.5 * lift)
            continue;

        float2 radial = normalize(q.xz);
        // Advect long folds up the sheet. Turbulence in the folds tears
        // open gaps and leaves thin incandescent threads at their edges.
        float3 uv = float3(radial.x, q.y - 1.35 * phase, radial.y);
        float3 key = seed * float3(73.0, 19.0, 41.0);
        float ridge = noise3(uv * float3(1.85, 0.53, 1.85) + key);
        float frequency = 2.7 + 0.24 * fingers;
        float fold = noise3(uv * float3(frequency, 1.11, frequency) + key + 1.7 * ridge);
        float grain = noise3(uv * float3(12.1, 4.6, 12.1) + key + fold);
        float crest = smoothstep(0.44, 0.86, 0.77 * fold + 0.23 * grain);
        float bias = 0.73 + 0.27 * dot(radial, axis);
        float height = lift * bias * (0.14 + 0.39 * ridge + 0.16 * grain + 0.79 * crest);
        float rim = height - q.y;
        float tear = 0.41 * fold + 0.26 * ridge + 0.33 * grain;
        tear -= (0.23 + 0.36 * phase) * saturate(q.y / lift) + 0.16 * phase;
        if (rim <= 0.0 || tear < 0.12)
            continue;

        float lip = exp2(-21.0 * rim) * (0.27 + 0.73 * ridge);
        float streak = fold + 0.22 * (grain - 0.5);
        float crack = 1.0 - smoothstep(0.011, 0.067, abs(streak - 0.44));
        float hot = saturate(0.86 - 0.62 * phase + 0.22 * ridge + 0.23 * lip);
        float3 fire = lerp(float3(1.34, 0.057, 0.012), float3(5.4, 1.05, 0.135), hot * hot);
        float3 normal = normalize(float3(radial.x, -flare - dot(radial, lean), radial.y));
        float glint = pow(saturate(dot(reflect(rd, normal), normalize(originRelic - contact))), 14.0);
        float3 crust = float3(0.079, 0.027, 0.021) * (0.68 + grain);
        float3 sheet = crust + fire * (0.024 + 0.81 * lip + 0.58 * crack + 0.6 * smoothstep(0.54, 0.8, streak));
        sheet += float3(0.34, 0.23, 0.17) * glint;
        float coverage = smoothstep(0.12, 0.27, tear) * (1.0 - smoothstep(0.74, 1.0, phase));
        coverage *= saturate(rim * size * shot.z / d + 0.5);
        color = lerp(color, sheet, coverage * exp2(-0.012 * d));
        if (coverage > 0.5)
            depth = d;
    }
}

// The tips shed a primary glob and a staggered train of smaller beads.
// Choose the flight time, then solve the vertical speed for the landing
// elevation along each arc. Gravity remains 9.81 m/s^2 at every scale.
void impactDrops(float3 ro, float3 rd, float3 contact, float size, float age, float t, float drive, float bulk,
                 float seed, int fingers, float flight, inout float depth, inout float3 color)
{
    float2 across = float2(-rd.z, rd.x);
    float2 lean = rot(float2(0.18 + 0.18 * drive, 0.0), TAU * seed);
    int count = fingers + int(fingers * (0.45 + 0.55 * drive));
    [loop]
    for (int j = 0; j < count; ++j)
    {
        bool bead = j >= fingers;
        int spoke = bead ? j - fingers : j;
        float4 rnd = ejectaSeed(uint(seed * 1048576.0) + uint(j));
        float elapsed = age - flight * (0.053 * rnd.y + (bead ? 0.082 : 0.0));
        float duration = flight * (0.61 + 0.39 * rnd.z) * (bead ? 0.73 : 1.0);
        if (elapsed <= 0.0 || elapsed >= duration)
            continue;

        float u = elapsed / duration;
        float angle = TAU * (seed + 0.381966 * spoke + 0.068 * (rnd.y - 0.5));
        float2 outward = normalize(rot(float2(1.0, 0.0), angle) + lean);
        float travel = size * (1.31 + 0.79 * drive + 0.92 * rnd.w);
        float2 launch = contact.xz + outward * (0.23 * size);
        float2 xz = launch + outward * (travel * u);
        float radius = size * (0.038 + 0.055 * bulk + 0.064 * rnd.x * rnd.x) * (bead ? 0.49 : 1.0);
        // Reject by horizontal miss before sampling the landing height.
        float margin = 1.4 * radius + 0.015 * travel / duration + 1.6 * length(ro.xz - xz) / shot.z;
        if (abs(dot(across, xz - ro.xz)) > margin)
            continue;

        float landing = basaltHeight(launch + outward * travel, t + duration - elapsed);
        // During the passing crest the bed can move by more than an
        // entire chip's displacement. Let the terrain occlude those arcs.
        float dy = clamp(landing - contact.y, -1.2 * size, 2.2 * size);
        float vy = 4.905 * duration + dy / duration;
        float y = elapsed * (vy - 4.905 * elapsed);
        if (y < -0.19 * size)
            continue;
        float2 v = outward * (travel / duration);
        float3 velocity = float3(v.x, vy - 9.81 * elapsed, v.y);
        // drawMelt stretches the sprite up to 15 ms back along its
        // velocity. Clip that trail at launch, without altering the arc.
        velocity *= saturate(elapsed / 0.015);
        float heat = saturate(0.94 + 0.13 * rnd.z - u * (0.46 + 0.31 * rnd.x));
        float fade = smoothstep(-0.19, 0.0, y / size) * (1.0 - smoothstep(0.89, 1.0, u));
        drawMelt(ro, rd, float3(xz.x, contact.y + y, xz.y), velocity, radius * fade,
                 heat, rnd.x, depth, color);
    }
}

// A rising, expanding plume with an advected turbulent cap. Integrate
// only the visible chord in local coordinates. Optical-depth weighting
// keeps overlapping puffs independent of the order of the contact records.
float4 impactVapor(float3 ro, float3 rd, float depth, float3 contact, float size, float age,
                   float drive, float bulk, float seed, float t, float jitter)
{
    float rise = sqrt(age) * (0.44 + 0.56 * sqrt(age));
    // Enclose the source, the rising column and the downwind billows.
    // The lower jet only detaches after the pressure pulse has subsided.
    float width = 0.57 + (1.16 + 0.44 * bulk) * rise;
    float top = 0.62 + (3.52 + 1.51 * drive) * rise;
    float bottom = -0.12 + 0.84 * age * age * age;
    float height = 0.5 * (top - bottom);
    float2 wind = float2(1.1 + 0.78 * seed, -0.47) * age * age;
    float3 center = float3(0.5 * wind.x, bottom + height, 0.5 * wind.y);
    float3 invExtent = rcp(float3(width, height, width));
    float3 o = ((ro - contact) / size - center) * invExtent;
    float3 v = rd * invExtent;
    float vv = dot(v, v);
    float mid = -dot(o, v) / vv;
    float3 closest = o + v * mid;
    float chord = (1.0 - dot(closest, closest)) / vv;
    if (chord <= 0.0)
        return 0.0;
    float start = max(0.0, mid - sqrt(chord));
    float stop = min(depth / size, mid + sqrt(chord));
    if (stop <= start)
        return 0.0;

    float burst = smoothstep(0.0, 0.095, age) * (1.0 - smoothstep(0.44, 1.0, age));
    float opacity = burst * (2.10 + 1.12 * bulk + 1.03 * drive) / (0.69 + 0.87 * width);
    float3 sun = normalize(float3(-0.65, 0.47, 0.60));
    float3 sky = float3(0.37, 0.46, 0.58) * (0.78 + 0.55 * saturate(dot(rd, sun)));
    float3 lava = float3(1.0, 0.341, 0.131) * (0.63 + 1.74 * exp2(-6.6 * age) + 0.16 * cfPower(t));
    int steps = shot.w >= 2.0 ? 7 : 4;
    float ds = (stop - start) / steps;
    float4 sum = 0.0;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float3 p = o + v * (start + ds * (i + jitter));
        float h = 0.5 + 0.5 * p.y;
        // Convect the noise with the flow. Wind bends the widening upper
        // column while a pair of thinner tendrils feeds it from below.
        float2 lateral = p.xz - (h * h - 0.5) * wind / width;
        float3 flow = float3(lateral.x, p.y - 1.72 * age, lateral.y) * (1.8 + 1.17 * rise);
        flow += seed * float3(19.0, 3.0, 57.0);
        float2 curl = float2(noise3(flow), noise3(flow.yzx + 5.2)) - 0.5;
        lateral += curl * (0.41 + 0.73 * h);
        float3 warp = flow * 1.91 + float3(curl.x, curl.y, -curl.x) * 1.7;
        float billow = noise3(warp) + 0.45 * noise3(warp.zxy * 2.17);
        float2 split = float2(0.16, -0.08) + curl.yx * 0.25;
        float2 a = lateral - split;
        float2 b = lateral + split;
        float jet = exp2(-35.0 * min(dot(a, a), dot(b, b))) * (1.0 - smoothstep(0.27, 0.67, h));
        float span = 0.29 + 0.64 * smoothstep(0.07, 0.75, h);
        float cloud = exp2(-1.66 * dot(lateral, lateral) / (span * span));
        cloud *= smoothstep(0.13, 0.52, h) * (1.0 - smoothstep(0.62 + 0.21 * curl.x, 0.98, h));
        float density = (0.84 * jet + 1.49 * cloud) * smoothstep(0.35, 1.08, billow);
        float tau = opacity * density * smoothstep(0.0, 0.31, 1.0 - dot(p, p)) * ds;
        float3 incident = sky * (0.76 + 0.67 * curl.y + 0.52 * saturate(dot(p, sun)));
        incident += lava * exp2(-1.18 * max(0.0, center.y + height * p.y));
        sum += float4(incident, 1.0) * tau;
    }
    return sum;
}

float3 impactSpray(float3 ro, float3 rd, inout float depth, float t, uint tile, float jitter, float3 color)
{
    uint2 grid = (uint2(shot.yz) + 15u) / 16u;
    uint base = grid.x * grid.y * 256u + tile * 64u;
    float4 vapor = 0.0;
    // Finish all opaque surfaces before clipping vapor to depth. Remember
    // populated words so empty tiles pay only one scan of the 64 masks.
    uint2 occupied = 0u;
    [loop]
    for (int iteration = 0; iteration < 2; ++iteration)
    {
        uint word = 0u;
        uint bits = 0u;
        [loop]
        while (bits != 0u || (iteration == 0 ? word < 64u : any(occupied != 0u)))
        {
            if (bits == 0u)
            {
                if (iteration == 0)
                {
                    bits = tiles[base + word];
                    if (bits != 0u)
                    {
                        uint bit = 1u << (word & 31u);
                        occupied |= word < 32u ? uint2(bit, 0u) : uint2(0u, bit);
                    }
                    ++word;
                }
                else
                {
                    bool low = occupied.x != 0u;
                    uint mask = low ? occupied.x : occupied.y;
                    uint index = (low ? 0u : 32u) + firstbitlow(mask);
                    if (low)
                        occupied.x &= occupied.x - 1u;
                    else
                        occupied.y &= occupied.y - 1u;
                    bits = tiles[base + index];
                    word = index + 1u;
                }
                continue;
            }

            uint id = (word - 1u) * 32u + firstbitlow(bits);
            bits &= bits - 1u;
            Shard s = bodies[tiles[grid.x * grid.y * 320u + id]];
            float age = t - s.rotation.x;
            float size = s.halfLength;
            if (age <= 0.0 || age >= 1.6 || size <= 0.0)
                continue;

            float bulk = s.rotation.y / (s.rotation.y + 33.0);
            float drive = saturate((s.rotation.z - 3.0) / 18.0);
            float seed = s.rotation.w;
            float flight = min(1.37, sqrt(size) * (1.05 + 0.40 * drive + 0.12 * bulk));
            float life = min(1.6, 0.25 + 0.84 * flight + 0.24 * bulk);
            if (age >= (iteration == 0 ? 1.06 * flight : life))
                continue;

            float3 contact = s.center;
            contact.y = basaltHeight(contact.xz, s.rotation.x);
            // Blend back into the same haze that dissolves the distant floor.
            float visibility = 1.0 - 0.83 * smoothstep(28.0, 73.0, length(ro - contact));
            if (iteration == 1)
            {
                float4 plume = impactVapor(ro, rd, depth, contact, size, age / life, drive, bulk, seed, t, jitter);
                vapor += visibility * plume;
                continue;
            }

            // Tighten the culling pass's lifetime envelope to the current
            // front before iterating individual jets, especially for chips.
            float advance = age / flight;
            float radius = size * min(4.0, 0.75 + 8.3 * advance);
            float3 p = ro - contact;
            float along = clamp(-dot(p.xz, rd.xz) / max(dot(rd.xz, rd.xz), 0.0001), 0.0, depth);
            float3 nearest = p + rd * along;
            float verticalMargin = radius * abs(rd.y) / max(length(rd.xz), 0.001);
            if (dot(nearest.xz, nearest.xz) > radius * radius || nearest.y < -0.35 * size - verticalMargin ||
                nearest.y > 5.8 * size + verticalMargin)
                continue;
            int fingers = 5 + int(4.0 * bulk + 3.0 * drive);
            float phase = advance / (0.42 + 0.17 * bulk);
            float3 background = color;
            if (phase < 1.0)
                impactCrown(ro, rd, contact, size, phase, drive, bulk, seed, fingers, depth, color);
            impactDrops(ro, rd, contact, size, age, t, drive, bulk, seed, fingers, flight, depth, color);
            color = lerp(background, color, visibility);
        }
    }
    if (vapor.w > 0.00001)
        color = lerp(color, vapor.rgb / vapor.w, 1.0 - exp(-vapor.w));
    return color;
}

#endif
