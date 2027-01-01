#include "View.hlsli"
#include "Falls.hlsli"
#include "Grove.hlsli"
#include "Radiance.hlsli"
#include "Wings.hlsli"

struct Screen { float4 pos:SV_Position; float2 uv:TEXCOORD0; };
Screen VS(uint index:SV_VertexID)
{
    Screen s;
    s.uv=float2((index<<1)&2,index&2);
    s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);
    return s;
}
Texture2D<float4> Beauty:register(t0);
Texture2D<float> DistanceZ:register(t1);
float3 ReadColor(int2 p)
{
    return Beauty.Load(int3(clamp(p,int2(0,0),int2(Resolution)-1),0)).rgb;
}
float RainLayer(float2 uv,float layer,float z)
{
    float2 p=float2(uv.x*Aspect+(.12+.04*layer)*uv.y,uv.y)*float2(145,12)*layer;
    p.y+=Hash(floor(p.x))*21;
    p.y-=Time*(14+layer*4);
    float2 id=floor(p);
    float k=Hash2(id);
    float2 f=frac(p)-.5;
    float x=f.x+.34*sin(753*k);
    return smoothstep(.78,1,k)*saturate(1-abs(x)*6)*saturate(1-abs(f.y)*(2.1+5*Hash2(id+5)))
           *smoothstep(.3,3,z/layer);
}
float4 PostPS(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target
{
    float3 rd=Ray(uv);
    int2 px=int2(pos.xy);
    float3 c=ReadColor(px);
    // Subpixel foliage edges. Blend along the lower-contrast direction.
    float3 l=ReadColor(px-int2(1,0)), r=ReadColor(px+int2(1,0));
    float3 t=ReadColor(px-int2(0,1)), b=ReadColor(px+int2(0,1));
    float3 weights=float3(.26,.63,.11);
    float dx=dot(abs(l-r),weights),dy=dot(abs(t-b),weights);
    float3 along=dx<dy?(l+r)*.5:(t+b)*.5;
    c=lerp(c,along,.33*smoothstep(.038,.34,max(dx,dy)));
    float z=.06/max(1-DistanceZ.Load(int3(px,0)),.00005);
    float dist=min(68,z/max(.1,dot(rd,Forward)));
    // Integrate shafts in a moving canopy shadow field.
    float scatter=0;
    float jitter=Hash2(px);
    [unroll] for(int i=0;i<12;i++)
    {
        float3 p=Eye+rd*((i+jitter)*dist/12);
        float2 q=p.xz+(22-p.y)*Sun.xz/Sun.y;
        scatter+=smoothstep(.51,.86,Noise(q*.21+Time*.017))*smoothstep(.25,.66,Noise(q*.71))
                *saturate((24-p.y)*.125);
    }
    float glare=pow(saturate(dot(rd,Sun)),5);
    c+=(1-Storm)*float3(1,.82,.45)*scatter*(.14+glare)*min(1,dist*.025)*.21;
    float3 bloom=0;
    [unroll]for(int j=0;j<12;j++)
    {
        float angle=j*2.4;
        int2 shift=int2(float2(cos(angle),sin(angle))*(1+j*.85)*Resolution.y/720);
        bloom+=max(0,ReadColor(px+shift)-.85);
    }
    c+=bloom*.021;
    float rain=RainLayer(uv,1,z)+RainLayer(uv,1.74,z)*.7+RainLayer(uv,.55,z);
    c+=rain*.64*Storm*float3(.33,.42,.47)*(1+Flash);
    c=max(0,c-.007)*1.06*(1-.23*dot(uv-.5,uv-.5));
    c=saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));
    c=pow(c,1/2.2);
    return float4(c+(jitter-.5)/255,1);
}
