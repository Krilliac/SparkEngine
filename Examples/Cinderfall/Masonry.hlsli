// The masonry skin follows the mean launch for the first few frames while
// the Jolt drums, facing stones and voussoirs separate beneath it. Thereafter
// only the anchored feet need ray marching. Work in mirrored X throughout.
float4 bayPose(float z, float t)
{
    float distanceToBay = length(float2(6.8, z));
    // Use the same first 120 Hz tick at or beyond wave arrival as Fracture.
    float release = ceil(distanceToBay * (120. / 24.)) / 120.;
    float age = max(0., cfAge(t) - release);
    float speed = 16. - .22 * (distanceToBay - 7.65);
    float2 drive = float2(6.8, z) * (speed / distanceToBay);
    return float4(drive.x, 5.6, drive.y, age);
}

float courseOffset(float3 q, float side, float z, out float joint)
{
    // Keep the fracture coordinate independent of X, so the same piece can
    // be identified in the inverse and forward transforms for velocity.
    float split = q.y + .061 * sin(q.z * 5.3 + z) + .044 * sin(q.z * 8.1);
    float layer = (split - 1.68) / .68;
    joint = abs(frac(layer + .5) - .5) * .68;
    return 3.7 * (cfHash(float3(floor(layer), side, z)) - .5);
}

float2 nave(float3 p, float t)
{
    float side = p.x < 0 ? -1. : 1.;
    float z = clamp(7. * floor(p.z / 7.) + 3.5, -17.5, 17.5);
    float3 local = float3(abs(p.x) - 6.8, p.y, p.z - z);
    float4 pose = bayPose(z, t);
    float baseRadius = length(local.xz);
    float toe = length(float2(local.x - 11.68, local.z));
    float breakHeight = 1.64 + .087 * sin(4.5 * local.x + z) + .065 * sin(6.3 * local.z);
    float plinth = min(baseRadius - (.75 + .56 * saturate(1. - p.y / 2.7)), toe - .68);
    float2 result = float2(max(plinth, p.y - breakHeight), 1.);
    float trim = max(abs(p.y - 1.27) - .068, baseRadius - 1.1);
    result = nearer(result, float2(trim, 2.));

    [branch] if (pose.w < .11)
    {
        float3 q = local - pose.xyz * pose.w;
        float joint;
        q.x -= pose.w * courseOffset(q, side, z, joint);
        float radius = length(q.xz);
        float turn = atan2(q.z, q.x + .00001);
        float flute = .047 * cos(turn * 12.) + .017 * cos(turn * 24.);
        float capital = saturate(1. - abs(q.y - 7.4) * 1.4);
        float foot = .56 * saturate(1. - q.y / 2.7);
        float shaft = radius - (.75 + foot + flute + .31 * capital);
        shaft = max(shaft, q.y - 12.56);
        float collar = abs(abs(q.y - 7.4) - .43) - .072;
        float band = max(min(collar, abs(q.y - 1.8) - .09), radius - 1.04);
        float2 skin = nearer(float2(shaft, 1.), float2(band, 2.));

        // A half-arch belongs to its springing pier, including its wave time.
        float arc = length(float2(4.65 - abs(q.z), max(q.y - 7.4, 0.))) - 4.65;
        float rib = min(length(float2(q.x, arc)) - .38, length(float2(abs(q.x) - .39, arc - .21)) - .19);
        float gilt = length(float2(abs(q.x) - .48, arc - .025)) - .053;
        float ends = max(abs(q.z) - 3.5, abs(z + q.z) - 17.5);
        float archLimit = max(7.4 - q.y, ends);
        skin = nearer(skin, float2(max(rib, archLimit), 1.));
        skin = nearer(skin, float2(max(gilt, archLimit), 2.));
        float support = length(float2(q.x - 6.5, q.y - 4.8)) - 6.55;
        skin = nearer(skin, float2(max(length(float2(support, q.z)) - .33, -q.x), 1.));

        // Open the sloped joints progressively, then strip the last thin
        // bridge inside each moving block. Never rotate a shaft into the floor.
        float release = smoothstep(0., .11, pose.w);
        skin.x = max(skin.x + .28 * release, 1.42 - q.y);
        skin.x = max(skin.x, (.46 * release - joint) * .76);
        result = nearer(result, skin);
    }

    return result;
}

float3 previousStone(float3 p, float t, float oldTime)
{
    float side = p.x < 0 ? -1. : 1.;
    float z = clamp(7. * floor(p.z / 7.) + 3.5, -17.5, 17.5);
    float4 pose = bayPose(z, t);
    if (pose.w <= 0. || pose.w >= .11 || p.y < 1.8)
        return p;
    float3 q = float3(abs(p.x) - 6.8, p.y, p.z - z) - pose.xyz * pose.w;
    float joint;
    float3 motion = pose.xyz;
    motion.x = side * (motion.x + courseOffset(q, side, z, joint));
    return p - motion * (pose.w - bayPose(z, oldTime).w);
}
