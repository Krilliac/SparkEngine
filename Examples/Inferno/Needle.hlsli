// Forest.h emits each spray with its attached edge AB and its free tip C.
// Keep the cutout in the moving triangle's frame, even when the crown falls.
bool KeepNeedle(float2 bary, uint primitive, float distanceToHit)
{
    float t = bary.y;
    float side = 2 * bary.x + t - 1;
    float spread = abs(side);
    float edge = spread / max(1 - t, .00001);
    if (t < .035 || edge < .36)
        return true;

    Vertex root = Mesh[primitive * 3];
    if (root.tint & 0x80000000u)
        return true;

    // Stagger the shoots on either side of the central stem. Their axes
    // sweep towards C. Taper each one independently towards the silhouette.
    float2 key = float2(primitive & 1023u, primitive >> 10);
    float seed = Hash(float3(key, side < 0 ? 17 : 43));
    float along = t - spread * (.25 + .19 * seed + .13 * spread);
    float shoot = along * (6 + 4 * seed) + 23 * seed;
    float lengthSeed = Hash(float3(key, floor(shoot)));
    float taper = 1 - abs(2 * frac(shoot) - 1);
    float reach = .414 + (.365 + .24 * lengthSeed) * taper;

    // A shadow ray's distanceToHit starts at the receiver. Use distance
    // from the eye to the same anchor for all queries, so the holes agree.
    // Rain probes pass a negative distance to keep contacts independent of the camera.
    float farFade = distanceToHit < 0 ? 0 : smoothstep(13, 42, length(root.p - Eye));
    float barb = (along - .18 * spread) * (31 + 12 * seed) + 5 * seed;
    float fringe = 1 - abs(2 * frac(barb) - 1);
    reach += lerp(.17 * fringe, .085, farFade);
    reach = lerp(reach, .75, .52 * farFade);
    return edge * smoothstep(.035, .115, t) <= reach;
}

float3 NeedleRGB(uint tint)
{
    return float3((tint >> 16) & 255, (tint >> 8) & 255, tint & 255) / 255.;
}

// Interpolate the actual growth at the vertices, including the attachment
// points on neighboring shoots. A local barycentric gradient resets at AB.
float3 NeedleTint(Vertex a, Vertex b, Vertex c, float2 bary)
{
    float3 w = float3(1 - bary.x - bary.y, bary);
    float3 rgb = NeedleRGB(a.tint) * w.x + NeedleRGB(b.tint) * w.y + NeedleRGB(c.tint) * w.z;
    uint3 growth = (uint3(a.tint, b.tint, c.tint) >> 24) & 15u;
    float tip = dot(float3(growth), w) / 15.;
    return pow(rgb, 2.2) * lerp(float3(.61,.74,.69), float3(1.54,1.38,.82), tip);
}
