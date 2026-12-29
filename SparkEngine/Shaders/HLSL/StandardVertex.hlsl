#ifndef SPARK_STANDARD_VERTEX_HLSL
#define SPARK_STANDARD_VERTEX_HLSL

// Keep b0-b2 compatible with the enhanced basic material layout.
cbuffer PerFrame : register(b0)
{
    matrix ViewMatrix;
    matrix ProjectionMatrix;
    matrix ViewProjectionMatrix;
    float3 CameraPosition;
    float  Time;
    float3 CameraDirection;
    float  DeltaTime;
    float2 ScreenResolution;
    float2 InvScreenResolution;

    // Lighting parameters
    float3 DirectionalLightDir;
    float  DirectionalLightIntensity;
    float3 DirectionalLightColor;
    float  AmbientIntensity;
    float3 AmbientColor;
    float  _padding1;
};

cbuffer PerObject : register(b1)
{
    matrix WorldMatrix;
    matrix WorldViewProjectionMatrix;
    matrix WorldInverseTransposeMatrix;
    matrix PreviousWorldMatrix;
    float3 ObjectPosition;
    float  ObjectScale;
    float4 ObjectColor;
    float4 MaterialProperties; // x: metallic, y: roughness, z: emissive, w: alpha
    float4 UVTiling;           // xy: tiling, zw: offset
};

cbuffer PerMaterial : register(b2)
{
    float4 AlbedoColor;
    float  MetallicFactor;
    float  RoughnessFactor;
    float  NormalScale;
    float  OcclusionStrength;
    float  EmissiveFactor;
    float  AlphaCutoff;
    float2 _materialPadding;
};

cbuffer StandardShadow : register(b3)
{
    matrix LightViewProjection;
    float FogDensity;
};

struct VS_INPUT
{
    float3 Position : POSITION;
    float3 Normal   : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float4 Color    : COLOR0;
    float4 Tangent  : TANGENT;
};

struct VS_OUTPUT
{
    float4 Position       : SV_POSITION;
    float2 TexCoord0      : TEXCOORD0;
    float3 WorldPosition  : TEXCOORD1;
    float3 Normal         : NORMAL;
    float3 Tangent        : TANGENT;
    float3 Bitangent      : BINORMAL;
    float3 ViewDirection  : TEXCOORD2;
    float4 ShadowPosition : TEXCOORD3;
    float4 ScreenPosition : TEXCOORD4;
    float FogFactor       : TEXCOORD5;
    float4 Color          : COLOR0;
};

float3 NormalizeOr(float3 v, float3 fallback)
{
    float len2 = dot(v, v);
    return len2 > 1e-8f ? v * rsqrt(len2) : fallback;
}

VS_OUTPUT VSMain(VS_INPUT input)
{
    VS_OUTPUT o;
    float4 world = mul(float4(input.Position, 1.0f), WorldMatrix);
    o.Position = mul(world, ViewProjectionMatrix);
    o.ScreenPosition = o.Position;
    o.WorldPosition = world.xyz;
    o.ViewDirection = CameraPosition - world.xyz;
    o.ShadowPosition = mul(world, LightViewProjection);
    o.FogFactor = exp(-max(FogDensity, 0.0f) * length(o.ViewDirection));
    o.TexCoord0 = input.TexCoord * UVTiling.xy + UVTiling.zw;
    o.Color = input.Color * ObjectColor;
    float3 N = NormalizeOr(mul(input.Normal, (float3x3)WorldInverseTransposeMatrix), float3(0, 1, 0));
    float3 T = mul(input.Tangent.xyz, (float3x3)WorldMatrix);
    float3 axis = abs(N.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    o.Normal = N;
    o.Tangent = NormalizeOr(T - N * dot(N, T), normalize(cross(axis, N)));
    o.Bitangent = cross(N, o.Tangent) * (input.Tangent.w < 0.0f ? -1.0f : 1.0f);
    return o;
}

#ifndef SPARK_STANDARD_PIXEL_HLSL
VS_OUTPUT main(VS_INPUT input)
{
    return VSMain(input);
}
#endif
#endif
