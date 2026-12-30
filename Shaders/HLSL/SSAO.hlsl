cbuffer CB : register(b1)
{
    float4x4 InvProj;
    float2 ScreenSize;
    float Radius;
    float Bias;
};
Texture2D DepthTex : register(t0);
SamplerState Sam : register(s0);

static const float2 samples[16] = {
    float2(1,0), float2(-1,0), float2(0,1), float2(0,-1),
    float2(.707,.707), float2(-.707,.707), float2(.707,-.707), float2(-.707,-.707),
    float2(1,1), float2(-1,1), float2(1,-1), float2(-1,-1),
    float2(.5,0), float2(-.5,0), float2(0,.5), float2(0,-.5)
};

bool ViewDepth(float2 uv, out float viewZ)
{
    float depth = DepthTex.SampleLevel(Sam, uv, 0).r;
    float4 v = mul(float4(uv * 2 - 1, depth, 1), InvProj);
    viewZ = 0.0;
    if (!all(isfinite(v)) || abs(v.w) < 1e-6)
        return false;
    viewZ = v.z / v.w;
    return isfinite(viewZ);
}

float4 main(float2 uv : TEXCOORD) : SV_Target
{
    float center;
    if (!ViewDepth(uv, center) || !all(isfinite(ScreenSize)) || any(ScreenSize < 1.0) ||
        !(Radius > 0.0 && Radius <= 1e6) || !(Bias >= 0.0))
        return float4(1, 1, 1, 1);

    float occlusion = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        float2 offset = samples[i] / ScreenSize * Radius;
        float neighbor;
        if (ViewDepth(uv + offset, neighbor) && center - neighbor > Bias)
            occlusion += 1.0;
    }
    float ao = 1.0 - occlusion / 16.0;
    return float4(ao, ao, ao, 1.0);
}
