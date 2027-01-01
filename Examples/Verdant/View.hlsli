// Metres, +Y up. Linear lighting until the final display pass.
cbuffer View : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; uint Pass;
    float2 Resolution; float Storm; float Wet;
    float3 Sun; float Flash;
    uint GIMode; uint Iteration; float WindStrength; float GIIntensity;
    float ReflectionHeight; uint Reflecting; uint Reflections; uint Puddles;
};
StructuredBuffer<float4> Plants:register(t2);
float3 Indirect(float3 p,float3 n,float3 view,float3 albedo,float roughness);
float Hash(float p)
{
    float3 h=frac(p*float3(.1031,.11369,.13787));
    h+=dot(h,h.yzx+19.19);
    return frac((h.x+h.y)*h.z);
}
float Hash2(float2 p)
{
    float3 q=frac(p.xyx*float3(.1031,.1030,.0973));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float Noise(float2 p)
{
    float2 i=floor(p),f=frac(p);
    f=f*f*(3-2*f);
    return lerp(lerp(Hash2(i),Hash2(i+float2(1,0)),f.x),
                lerp(Hash2(i+float2(0,1)),Hash2(i+1),f.x),f.y);
}
float Fbm(float2 p)
{
    float a=0;
    [unroll] for(int i=0;i<4;i++)
    {
        a+=Noise(p)*exp2(-1-i);
        p=mul(float2x2(1.62,1.21,-1.21,1.62),p)+7.23;
    }
    return a*1.066667;
}
float Bank(float z){return (1-smoothstep(30,46,z))*1.75*sin(.134*z)+smoothstep(30,85,-z)*(8*sin(.046*z)+4*sin(.089*z));}
float WidthAt(float z){return 3.2+1.7*smoothstep(30,85,-z)+.55*sin(.28*z)+6.5*smoothstep(27,45,z);}
float Ground(float2 p)
{
    float shore=abs(p.x-Bank(p.y))-WidthAt(p.y);
    float w=Noise(p*.41);
    float bank=shore*.58+.85*(w-.5)+.26*(Noise(p*1.63)-.5);
    float low=max(-3.0,min(bank,2.2+7*Noise(p*.061)));
    float side=smoothstep(4,15,abs(p.x));
    float cliff=54.15+side*(Noise(p*.083)*10-8);
    float lip=23.8+side*(16*Noise(p*.086)+3*w-2);
    return lerp(low,lip,smoothstep(cliff-.35-side*4,cliff+.35+side*2,p.y));
}
float4 Project(float3 p)
{
    float3 q=p-Eye;
    float z=dot(q,Forward);
    return float4(dot(q,Right)/(Aspect*TanHalf),dot(q,Up)/TanHalf,z-.06,z);
}
float3 Ray(float2 uv)
{
    float2 b=(uv*2-1)*float2(Aspect,-1)*TanHalf;
    return normalize(Forward+b.x*Right+b.y*Up);
}
float Fog(float3 p)
{
    return 1-exp(-length(p-Eye)*lerp(.0085,.022,Storm)*exp(-.032*max(0,p.y)));
}
float3 Haze(float3 p,float3 c)
{
    float light=pow(saturate(dot(normalize(p-Eye),Sun)),6);
    float3 sky=lerp(float3(.49,.70,.62)+light*float3(1.2,.83,.31),float3(.18,.29,.37),Storm);
    return lerp(c,sky*(1+2*Flash),Fog(p));
}
