static const float PI = 3.14159265358979323846;

cbuffer PerFrame : register(b1)
{
    float4x4 World; float4x4 View; float4x4 Projection;
    float3   CameraPos; float    _padding;
};
Texture2D AlbedoMap       : register(t0);
Texture2D NormalMap       : register(t1);
Texture2D MetalRoughMap   : register(t2);
Texture2D OcclusionMap    : register(t3);
SamplerState SamplerLinear: register(s0);
struct VS_IN { float3 Pos:POSITION; float3 Norm:NORMAL; float2 UV:TEXCOORD0; float3 Tangent:TANGENT; };
struct PS_IN { float4 Pos:SV_POSITION; float3 WorldPos:TEXCOORD0; float3 Normal:NORMAL; float2 UV:TEXCOORD1; float3 Tangent:TEXCOORD2; };

// Cofactor/adjugate normal transform handles non-uniform scale without requiring
// a separate WorldInverseTranspose constant buffer slot.
float3 TransformNormalAdjugate(float3 n, float3x3 m)
{
    float3 c0 = cross(m[1], m[2]);
    float3 c1 = cross(m[2], m[0]);
    float3 c2 = cross(m[0], m[1]);
    float3 worldN = n.x * c0 + n.y * c1 + n.z * c2;
    float lenSq = dot(worldN, worldN);
    return (lenSq > 1e-12) ? (worldN * rsqrt(lenSq)) : float3(0.0, 1.0, 0.0);
}

PS_IN VS_Main(VS_IN input)
{
    PS_IN o; float4 worldPos = mul(float4(input.Pos,1), World);
    o.WorldPos = worldPos.xyz;
    o.Pos = mul(mul(worldPos, View), Projection);
    float3x3 world3 = (float3x3)World;
    o.Normal = TransformNormalAdjugate(input.Norm, world3);
    float3 worldT = mul(input.Tangent, world3);
    o.Tangent = (dot(worldT, worldT) > 1e-12) ? normalize(worldT) : float3(1.0, 0.0, 0.0);
    o.UV = input.UV; return o;
}
float3 FresnelSchlick(float cosTheta, float3 F0) { return F0 + (1-F0)*pow(saturate(1-cosTheta),5); }
float DistributionGGX(float3 N, float3 H, float rough)
{
    float a2=rough*rough; a2*=a2;
    float NdotH=max(dot(N,H),0);
    float denom=NdotH*NdotH*(a2-1)+1;
    return a2/max(PI*denom*denom, 1e-6);
}
float GeometrySchlickGGX(float NdotV,float rough)
{
    float k=(rough+1)*(rough+1)/8;
    return NdotV/(NdotV*(1-k)+k);
}
float GeometrySmith(float3 N,float3 V,float3 L,float rough)
{
    return GeometrySchlickGGX(max(dot(N,V),0),rough)*GeometrySchlickGGX(max(dot(N,L),0),rough);
}
// Karis analytical split-sum DFG approximation for Filament multi-scattering GGX compensation.
float2 EnvBRDFApprox(float rough, float NdotV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}
// Kaplanyan & Antonov geometric normal-variance specular anti-aliasing.
float ApplyGeometricSpecularAA(float3 N, float rough)
{
    float3 dndu = ddx(N);
    float3 dndv = ddy(N);
    float variance = 0.25 * (dot(dndu, dndu) + dot(dndv, dndv));
    float kernelRoughness2 = min(2.0 * variance, 0.18);
    return sqrt(saturate(rough * rough + kernelRoughness2));
}
float4 PS_Main(PS_IN i):SV_Target
{
    float3 albedo=pow(max(AlbedoMap.Sample(SamplerLinear,i.UV).rgb, 0.0),2.2);
    float3 N=normalize(i.Normal);
    float3 V=normalize(CameraPos-i.WorldPos);
    float metal=saturate(MetalRoughMap.Sample(SamplerLinear,i.UV).r);
    float rough=clamp(MetalRoughMap.Sample(SamplerLinear,i.UV).g, 0.045, 1.0);
    rough=ApplyGeometricSpecularAA(N, rough);
    float ao=saturate(OcclusionMap.Sample(SamplerLinear,i.UV).r);
    float3 L=normalize(float3(-0.5,-1,-0.3));
    float3 H=normalize(V+L);
    float NdotV=max(dot(N,V), 1e-4);
    float NdotL=max(dot(N,L), 0.0);
    float3 F0=lerp(float3(0.04,0.04,0.04),albedo,metal);
    float NDF=DistributionGGX(N,H,rough);
    float G=GeometrySmith(N,V,L,rough);
    float3 F=FresnelSchlick(max(dot(H,V),0),F0);
    float3 spec=(NDF*G*F)/max(4*NdotV*NdotL, 0.0001);
    // Google Filament multi-scattering GGX energy compensation
    float2 dfg=EnvBRDFApprox(rough, NdotV);
    float dfgSum=max(dfg.x + dfg.y, 1e-4);
    float3 energyComp=1.0 + F0 * (1.0 / dfgSum - 1.0);
    spec*=energyComp;
    float3 kD=(1-F)*(1-metal);
    float3 Lo=(kD*albedo/PI+spec)*NdotL;
    float3 ambient=float3(0.03,0.03,0.03)*albedo*ao;
    float3 color=ambient+Lo;
    color=pow(max(color, 0.0),1/2.2);
    return float4(color,1);
}
