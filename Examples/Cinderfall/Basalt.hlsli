#ifndef CINDERFALL_BASALT_HLSLI
#define CINDERFALL_BASALT_HLSLI

// Distance from the blast origin to the undisturbed ground. Using this
// reference surface keeps the wave single-valued as it crosses the crater.
float basaltRange(float2 q)
{
    return sqrt(dot(q, q) + 25.0);
}

// Two families of faults kink where they cross the central basin.
float basaltFault(float2 q)
{
    float2 axis = float2(dot(q, float2(0.94, 0.342)), dot(q, float2(-0.342, 0.94)));
    float2 joint = axis + float2(0.32, -0.24) * abs(axis.yx + float2(0.0, 1.6));
    float2 span = float2(5.1, 6.2);
    float2 edge = abs(frac(joint / span + 0.5) - 0.5) * span;
    return min(edge.x, edge.y);
}

float basaltHeight(float2 q, float t)
{
    if (t <= 12.3)
        return 0.0;

    float distanceToStar = basaltRange(q);
    float age = cfAge(t);
    if (age < 0.14)
    {
        float pull = cfIn(t) * (1.0 - smoothstep(0.0, 0.14, age));
        float r = distanceToStar - 5.0;
        return pull * exp2(-0.19 * r) * (0.74 + 0.24 * sin(1.8 * r + 19.0 * cfIn(t)));
    }

    // Non-overlapping lobes keep |slope| below 1.12 and crest below 1.18.
    float behind = 24.0 * age - distanceToStar;
    if (behind < 9.6)
    {
        float3 x = (behind - float3(1.6, 4.8, 8.0)) / 1.6;
        float3 lobes = saturate(1.0 - x * x);
        return dot(lobes * lobes, float3(1.16, -1.08, 0.63));
    }

    // The collapsed bowl, upthrown rim and V-cut trenches remain after the
    // rebound. Their slope bounds (0.45 + 0.47 + 0.29) fit the same ray step.
    float basin = -1.95 + 2.66 * smoothstep(5.0, 14.0, distanceToStar);
    basin -= 0.71 * smoothstep(14.0, 20.0, distanceToStar);
    float trench = 0.44 * saturate(1.0 - basaltFault(q));
    return smoothstep(9.6, 22.0, behind) * (basin - trench);
}

// Vertical residual. A 0.62 step multiplier bounds the full 3D gradient.
float cfTerrain(float3 p, float t)
{
    if (t <= 12.3)
        return p.y;
    return p.y - basaltHeight(p.xz, t);
}

// Cinderfall volcanic floor. World +Y is up, and the stream flows toward -Z.
// The value and its two local derivatives share the same four lattice samples.
// Wrapping before hashing lets the molten surface advect continuously for 24 s.
float3 basaltNoise(float2 uv)
{
    float2 f = frac(uv);
    float2 cell = floor(uv);
    float2 row = frac((cell.y + float2(0.0, 1.0)) / 16.0) * 16.0;
    float2 column = cell.x + float2(0.0, 1.0);
    float4 h = frac(column.xyxy * 0.1031 + row.xxyy * 0.11369 + 0.731);
    h *= h + 33.33;
    h = frac(h * (h + h));
    float2 w = f * f * (3.0 - 2.0 * f);
    float2 slopes = 6.0 * f * (1.0 - f);
    float2 rows = lerp(h.xz, h.yw, w.x);
    return float3(lerp(rows.x, rows.y, w.y), slopes.x * lerp(h.y - h.x, h.w - h.z, w.y),
                  slopes.y * (rows.y - rows.x));
}

// A pair of nearest sites gives both distance to the fracture and its bevel normal.
float4 basaltFracture(float2 uv)
{
    float2 tile = floor(uv);
    float2 local = frac(uv);
    float2 nearest = 0.0;
    float2 second = 0.0;
    float2 dist = 8.0;
    float seed = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y);
            float3 h = frac((tile + offset).xyx * float3(0.1031, 0.1030, 0.0973));
            h += dot(h, h.yzx + 33.33);
            h = frac((h.xxy + h.yzz) * h.zyx);
            float2 d = offset + 0.09 + 0.82 * h.xy - local;
            float r2 = dot(d, d);
            bool first = r2 < dist.x;
            second = first ? nearest : (r2 < dist.y ? d : second);
            nearest = first ? d : nearest;
            seed = first ? h.z : seed;
            dist = float2(min(dist.x, r2), first ? dist.x : min(dist.y, r2));
        }
    }
    float2 across = second - nearest;
    float invLength = rsqrt(max(dot(across, across), 0.0001));
    return float4(0.5 * (dist.y - dist.x) * invLength, across * invLength, seed);
}

// Return elevation, surface gradient and signed distance inland from the river.
float4 basaltBank(float2 q)
{
    float2 phase = q.y * float2(0.48, 0.23);
    float center = dot(sin(phase), float2(1.45, 0.93));
    float derivative = dot(cos(phase), float2(0.696, 0.2139));
    float3 ridge = basaltNoise(q * 0.91 + 11.2);
    float3 shelf = basaltNoise(float2(q.x + q.y, q.y - q.x) * 0.34);
    float side = sign(q.x - center);
    float inland = abs(q.x - center) - 1.85 + 1.5 * (shelf.x - 0.5) + 0.67 * (ridge.x - 0.5);
    float2 slope = side * float2(1.0, -derivative) + 0.61 * ridge.yz
                 + 0.51 * float2(shelf.y - shelf.z, shelf.y + shelf.z);
    float ramp = saturate((inland + 0.36) / 1.05);
    float bank = ramp * ramp * (3.0 - 2.0 * ramp);
    float height = 0.07 + 0.39 * ridge.x;
    float2 grad = height * slope * (6.0 / 1.05) * ramp * (1.0 - ramp) + 0.355 * bank * ridge.yz;
    return float4(height * bank, grad, inland);
}

// Intersect a shallow height field front to back. Fade the displacement toward
// grazing angles where the ray would otherwise skip across whole rock shelves.
float2 basaltParallax(float2 q, float3 v)
{
    if (v.y <= 0.035)
        return q;
    float2 ray = v.xz * (smoothstep(0.035, 0.21, v.y) / max(v.y, 0.18));
    float previous = 0.48;
    float lastGap = previous - basaltBank(q + ray * previous).x;
    [loop]
    for (int i = 1; i <= 6; ++i)
    {
        float h = 0.08 * (6 - i);
        float gap = h - basaltBank(q + ray * h).x;
        if (gap <= 0.0)
        {
            float hit = lerp(previous, h, saturate(lastGap / max(lastGap - gap, 0.00001)));
            return q + ray * hit;
        }
        previous = h;
        lastGap = gap;
    }
    return q;
}

float3 basaltReflection(float3 pos, float3 view, float3 normal, float t, float pulse, float wet)
{
    float angle = t * 0.261799388;
    float3 light = float3(0.0, 5.0, 0.0) - pos;
    float3 bounce = reflect(-view, normal);
    float along = max(0.0, dot(light, bounce));
    float miss = length(light - bounce * along);
    // Project the reflection ray into the moving outer dial's plane, with
    // enough width to cover the gold filigree and the garnets around its rim.
    float3 axis = float3(0.0, 0.0, 1.0);
    axis.yz = rot(axis.yz, -0.41 * sin(angle + 0.4));
    axis.xy = rot(axis.xy, -0.32 - 0.25 * cos(angle));
    float facing = dot(axis, bounce);
    float hit = dot(axis, light) * facing / max(facing * facing, 0.0001);
    float ring = abs(length(light - max(0.0, hit) * bounce) - 3.04);
    float radius = max(0.1, cfRadius(t));
    float rim = miss - radius;
    float core = 0.14 * (1.0 - smoothstep(0.66 * radius, radius, miss)) + exp2(-8.0 * rim * rim);
    float halo = rcp(1.0 + 0.38 * miss * miss);
    float fresnel = 1.0 - saturate(dot(normal, view));
    float spec = (0.08 + 0.92 * fresnel * fresnel) * wet;
    float3 radiance = float3(5.8, 2.3, 0.59) * core + float3(2.6, 0.58, 0.11) * halo;
    if (cfAge(t) < 0.0 && hit > 0.0)
        radiance += float3(3.3, 1.05, 0.23) * exp2(-15.0 * ring * ring);
    return spec * radiance * (0.72 * radius / 1.65 + 2.7 * pulse);
}

float3 groundShade(float3 p, float3 v, float t)
{
    float cycle = frac(t / 24.0);
    float angle = 6.2831853 * cycle;
    float age = cfAge(t);
    float pull = cfIn(t) * (1.0 - smoothstep(0.0, 0.14, age));
    float pulse = smoothstep(0.0, 0.075, age) * exp2(-2.85 * max(age, 0.0));
    float range = basaltRange(p.xz);
    float2 radial = p.xz / range;
    float behind = 24.0 * age - range;
    float crest = 1.0 - smoothstep(0.0, 1.6, abs(behind - 1.6));
    float wake = smoothstep(0.0, 2.6, behind) * exp2(-0.044 * max(behind, 0.0));
    float damage = smoothstep(1.6, 9.6, behind);
    float2 e = float2(0.02, 0.0);
    float2 terrainSlope = 25.0 * float2(basaltHeight(p.xz + e.xy, t) - basaltHeight(p.xz - e.xy, t),
                                        basaltHeight(p.xz + e.yx, t) - basaltHeight(p.xz - e.yx, t));

    // Advect material coordinates opposite the physical motion. Compress on
    // the leading face, then separate the slabs and expose the melt below.
    float2 drift = radial * (pull * 1.65 - 1.78 * wake - 0.44 * crest - 1.25 * damage);
    float detail = smoothstep(0.045, 0.33, v.y);
    float2 q = basaltParallax(p.xz + drift, v);
    float4 bank = basaltBank(q);
    float3 rock = basaltNoise(q * 3.4 + 7.4);
    float3 grain = basaltNoise(q * 13.3 + 4.7);
    float3 grit = basaltNoise(q * 48.0);
    float2 warp = float2(rock.x - 0.5, grain.x - 0.5);
    float4 plate = basaltFracture(q * 1.12 + 0.22 * warp + 0.14 * bank.yz);
    float shore = bank.w + 0.31 * warp.x + 0.12 * warp.y;
    float spray = crest * (0.55 + 1.43 * rock.x + warp.y);
    float river = 1.0 - smoothstep(-0.22, 0.19, shore - spray + 0.6 * wake);

    // Two scales of convection, both exactly periodic in the downstream direction.
    float2 flow = q + radial * (2.7 * pull - 1.5 * wake);
    float2 stream = float2(flow.x * 1.8 + bank.w * 0.36, flow.y * 0.74 + 16.0 * cycle);
    float3 current = basaltNoise(stream + 0.21 * warp);
    float3 folds = basaltNoise(stream * 2.0 + 1.2 * current.x + 0.4 * warp);
    float ripple = sin(q.y * 13.0 + angle * 12.0 + 5.0 * current.x + q.x * 3.0);
    float heat = 0.59 * current.x + 0.32 * folds.x + 0.09 * grain.x + 0.035 * ripple;
    float melt = river * smoothstep(0.29, 0.59, heat);
    float softness = 0.008 + 0.027 * (1.0 - detail);
    float split = saturate(crest + wake * (0.35 + plate.w) + damage * (0.28 + 0.54 * plate.w));
    float fissure = 1.0 - smoothstep(0.006, 0.022 + softness + 0.096 * split, plate.x);
    float veins = 1.0 - smoothstep(0.003, 0.019 + softness, abs(rock.x + 0.14 * warp.y - 0.53));
    float radiant = exp2(-0.85 * max(0.0, shore));
    float cracks = fissure * (0.09 + 0.91 * radiant) + veins * (0.09 + 0.3 * radiant) * detail;
    float molten = saturate(melt + cracks * smoothstep(0.18, 0.63, heat + 0.11 * pulse));

    float bevel = 1.0 - smoothstep(0.0, 0.105 + 0.072 * split, plate.x);
    float2 rockSlope = bank.yz + 0.22 * rock.yz + detail * (0.16 * grain.yz + 0.11 * grit.yz);
    rockSlope -= plate.yz * bevel * (0.3 + plate.w + 1.2 * split);
    float2 liquidSlope = 0.047 * current.yz + 0.029 * folds.yz + float2(0.008, 0.039) * ripple;
    float2 slope = lerp(rockSlope, liquidSlope, river * (0.63 + 0.37 * melt));
    slope += terrainSlope;
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 pos = float3(q.x - drift.x, min(1.2, p.y + bank.x), q.y - drift.y);
    float3 toLight = float3(0.0, 5.0, 0.0) - pos;
    float diffuse = saturate(dot(n, normalize(toLight))) * rcp(1.0 + 0.022 * dot(toLight, toLight));
    float albedo = (0.48 + 0.63 * plate.w + 0.42 * grain.x) * (1.0 - 0.62 * bevel);
    float3 color = float3(0.023, 0.029, 0.043) * n.y + float3(0.21, 0.065, 0.019) * diffuse * (1.0 + pulse);
    color *= albedo * (0.57 + 0.86 * lerp(rock.x, grit.x, detail));
    color += float3(0.45, 0.047, 0.004) * radiant * (bevel + river) * (0.21 + heat);
    color += basaltReflection(pos, v, n, t, pulse, lerp(0.16 + 0.3 * rock.x, 1.0, river));
    float incandescence = smoothstep(0.38, 0.84, heat + 0.08 * pulse);
    float3 fire = lerp(float3(1.75, 0.085, 0.003), float3(7.3, 1.98, 0.17), incandescence);
    float dim = 1.0 - 0.94 * pull * pull;
    color *= dim + 4.0 * pulse;
    color += fire * molten * (0.81 * dim + 1.2 * pulse);
    float torn = fissure + 0.58 * veins + 0.35 * bevel;
    float whiteHeat = crest * (0.17 + molten + 0.64 * torn) * (0.4 + grain.x);
    color += float3(14.0, 5.8, 1.23) * whiteHeat;
    color += float3(6.2, 0.82, 0.044) * wake * torn * (0.22 + heat);
    // Charred shoulders flank a molten seam. The incandescent edges cool to
    // orange, leaving wide gaps in the smaller plates between the trenches.
    float fault = max(0.0, basaltFault(p.xz) + 0.19 * warp.x + 0.08 * warp.y);
    float lip = damage * (1.0 - smoothstep(0.18, 0.59, fault));
    float seam = damage * (1.0 - smoothstep(0.045, 0.24, fault));
    float afterglow = exp2(-0.34 * max(0.0, behind / 24.0));
    color *= 1.0 - 0.74 * lip;
    color += fire * (0.31 + 0.69 * afterglow) * (0.34 + heat) *
             (1.8 * seam + damage * fissure * (0.24 + 0.53 * plate.w));

    // Trace back from the visible floor to two sheets of ballistic spatter
    // launched at the crest. Sample each droplet at its launch coordinates.
    float flight = (behind - 1.6) / 24.0;
    if (flight > 0.0 && flight < 1.6 && v.y > 0.08)
    {
        [unroll]
        for (int i = 0; i < 2; ++i)
        {
            float height = 1.16 + flight * (4.2 + 1.6 * i - 4.9 * flight);
            float2 source = p.xz + v.xz * ((height - p.y) / v.y) - radial * flight * (2.0 + i);
            float2 cell = source * (2.3 + i);
            float seed = cfHash(float3(floor(cell), i + 0.57));
            float2 delta = frac(cell) - 0.25 - 0.5 * frac(seed * float2(7.1, 11.7));
            float glow = smoothstep(0.68, 0.98, seed) * smoothstep(0.0, 0.26, height - max(0.0, p.y));
            color += float3(9.8, 2.1, 0.16) * glow * exp2(-155.0 * dot(delta, delta));
        }
    }
    return color;
}

#endif
