cbuffer Camera : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; float DistanceRs;
    float2 Resolution; uint Flags; uint Samples;
    float Turbulence, Exposure, HDR, Roll;
    float3 Observer; float Fade;
}
#include "Cosmos.hlsli"

struct Vertex { float3 p; uint material; float3 n; uint tint; };
StructuredBuffer<Vertex> Hull : register(t1);
RaytracingAccelerationStructure Scene : register(t2);
Texture2D<float4> Radiance : register(t4);
SamplerState ClampSampler : register(s1);

float Grain(float3 v)
{
    v=frac(v*float3(.1031,.1030,.0973));
    v+=dot(v,v.yxz+33.33);
    return frac((v.x+v.y)*v.z);
}
float Stone(float3 p)
{
    float3 i=floor(p), w=frac(p);
    w=w*w*(3-2*w);
    float v=0;
    [unroll] for(int j=0;j<8;j++)
    {
        float3 k=float3(j&1,(j>>1)&1,j>>2);
        float3 a=1-abs(k-w);
        v+=Grain(i+k)*a.x*a.y*a.z;
    }
    return v;
}
float Occlusion(float3 p,float3 d,float limit)
{
    RayDesc ray={p,.002,d,limit};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> r;
    r.TraceRayInline(Scene,RAY_FLAG_NONE,255,ray);
    while(r.Proceed()){}
    return r.CommittedStatus()==COMMITTED_TRIANGLE_HIT ? 0 : 1;
}
float Surge()
{
    return (Flags&32)?0:smoothstep(29,34,Time)*(1-smoothstep(37,42,Time))*
        (.32+1.7*exp(-abs(Time-34.7)*4)+.83*exp(-abs(Time-36.8)*6));
}
float3 Vehicle(float3 d,float2 jitter)
{
    RayDesc ray={Eye,.025,d,600};
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(Scene,RAY_FLAG_NONE,255,ray);
    while(q.Proceed()){}
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT)
        return Cosmos(Observer,d);

    uint base=3*q.CommittedPrimitiveIndex();
    Vertex a=Hull[base], b=Hull[base+1], c=Hull[base+2];
    float2 uv=q.CommittedTriangleBarycentrics();
    float3 w=float3(1-uv.x-uv.y,uv);
    float3 p=Eye+q.CommittedRayT()*d;
    float3 n=normalize(a.n*w.x+b.n*w.y+c.n*w.z);
    n*=dot(n,d)>0?-1:1;
    uint id=a.material;
    float3 tint=pow(float3((a.tint>>16)&255,(a.tint>>8)&255,a.tint&255)/255.,2.2);
    if(id==7)return tint*6;
    if(id==8)return tint*(9+2*sin(31*Time));
    if(id==9)
    {
        float jet=Stone(p*float3(12,12,5)+float3(0,0,33*Time));
        float diamonds=pow(saturate(.5+.5*cos(19*p.z+jet*3+Time*4)),3);
        float hot=pow(saturate(dot(-d,n)),1.7);
        return tint*(.45+1.5*jet+diamonds*2.3)+float3(.22,.61,1)*hot*2;
    }
    if(id==10)return tint*15;
    float3 o=p+n*.006;
    float3 l=normalize(float3(.54,.68,.72)+float3(jitter,0)*.07);
    float3 rim=normalize(float3(-.88,.25,-.57));
    float3 gold=float3(1,.51,.22)*(1.9+14/max(2,DistanceRs));
    float3 blue=float3(.28,.41,.65);
    float coat=id==4?.93:id==2||id==3?.56:.13;
    float smoothness=id==6?10:id==4?200:54;
    if(id==6)
    {
        // Surface detail stays attached to individual facets during breakup.
        float3 rock=float3(w.xy*2,Grain(float3(base,2,7))*21);
        float vein=Stone(rock*3)+.44*Stone(rock*9)+.22*Stone(rock*18);
        tint*=.56+.6*vein;
        n=normalize(n+.17*(float3(vein,Stone(rock*4),Stone(rock*8))-.65));
    }
    float3 r=reflect(d,n);
    float fres=pow(1-saturate(-dot(n,d)),4);
    // Short occlusion rays keep the service hatches, fairings and drive struts grounded.
    float3 axis=normalize(cross(n,abs(n.y)<.94?float3(0,1,0):float3(1,0,0)));
    float3 arc=axis*jitter.x+cross(n,axis)*jitter.y;
    float ao=.45+.27*Occlusion(o,normalize(n+arc*.82),.55)
                +.28*Occlusion(o,normalize(n-arc*1.4),.84);
    if(id==0||id==1||id==5)
    {
        float glaze=1-smoothstep(29,33,Time);
        float grain=Stone(p*29)*.075+Stone(p*4)*.23;
        tint*=.64+glaze*(grain-.16);
    }
    if(id==4)tint*=.12;
    float3 diffuse=tint*(.039+.112*saturate(n.y))*(1-.72*coat)*ao;
    float3 spec=lerp(.06,tint,coat)+fres*.64;
    float3 key=.62*gold*Occlusion(o,l,150);
    float3 fill=.75*blue*Occlusion(o,rim,100);
    diffuse+=tint*(saturate(dot(n,l))*key+saturate(dot(n,rim))*fill*.87);
    float3 highlight=key*pow(saturate(dot(r,l)),smoothness)*4+fill*pow(saturate(dot(r,rim)),smoothness);
    float3 env=0;
    if(id==4||id==2||id==3||id==0)
    {
        if(Occlusion(o,r,80)>0)env=min(Cosmos(Observer,normalize(r+arc*(id==4?.001:.011))),8);
    }
    float3 hot=float3(1,.21,.026)*Surge();
    float3 varnish=env*(.022+.16*fres)*(id==0?1:0);
    float3 hull=diffuse+spec*(highlight+env*coat)+varnish+hot*(.025+.29*saturate(dot(n,-d)));
    if(!(Flags&64)) hull+=float3(.03,.28,.68)*saturate(-n.z)*exp(-abs(p.z+5.3))*saturate(1-abs(p.y)*.5);
    return hull;
}
struct Screen { float4 pos:SV_Position; float2 uv:TEXCOORD0; };
Screen VS(uint i:SV_VertexID)
{
    Screen s;
    s.uv=float2((i<<1)&2,i&2);
    s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);
    return s;
}
float4 BeautyPS(Screen s):SV_Target
{
    float3 light=0;
    float theta=6.283185*Grain(float3(floor(s.pos.xy),1));
    [loop] for(uint i=0;i<Samples;i++)
    {
        float2 sub=Samples==1?0:float2(i==0?-.375:i==1?.125:i==2?.375:-.125,
                                      i==0?-.125:i==1?-.375:i==2?.125:.375);
        float2 v=(s.uv+sub/Resolution)*2-1;
        float3 d=normalize(Forward+TanHalf*(v.x*Aspect*Right-v.y*Up));
        float f=theta+i*1.5707963;
        light+=max(0,Vehicle(d,float2(cos(f),sin(f))));
    }
    return float4(min(light/Samples,120),1);
}
float3 ST2084(float3 nits)
{
    float3 m=pow(saturate(nits/10000),.1593017578125);
    return pow((.8359375+18.8515625*m)/(1+18.6875*m),78.84375);
}
float4 PresentPS(Screen s):SV_Target
{
    float2 uv=s.uv;
    float3 col=Radiance.SampleLevel(ClampSampler,uv,0).rgb;
    if(!(Flags&128))
    {
        float3 glow=0;
        [unroll]for(uint k=0;k<36;k++)
        {
            float angle=k*2.399963;
            float u=(k+.5)/36;
            float2 du=float2(cos(angle)/Aspect,sin(angle))*(.001+.042*u*u);
            float3 lit=Radiance.SampleLevel(ClampSampler,uv+du,0).rgb;
            glow+=min(6,max(0,lit-.62))*(1-u*.75);
        }
        col+=.011*glow;
        // Diffraction from high-energy sources along the horizontal sensor axis.
        [unroll] for(int j=1;j<=10;j++)
        {
            float2 du=float2(.00032*j*j,0);
            float3 spikes=Radiance.SampleLevel(ClampSampler,uv+du,0).rgb+
                          Radiance.SampleLevel(ClampSampler,uv-du,0).rgb;
            col+=float3(.003,.005,.009)*min(6,max(0,spikes-6))/(1+.2*j);
        };
    }
    float2 e=uv-.5;
    col*=Exposure*Fade*(1-.54*dot(e,e));
    if(HDR!=0)
    {
        float3 nits=1000*col/(col+4);
        if(HDR==2)return float4(nits/80,1);
        float3 rec2020=mul(float3x3(.627404,.329283,.043313,.069097,.919540,.011363,.016391,.088013,.895596),nits);
        return float4(ST2084(rec2020),1);
    }
    col=col/(1+.09*col);
    col=col*(2.51*col+.03)/(col*(2.43*col+.59)+.14);
    return float4(pow(saturate(col),1/2.2)+(Grain(float3(s.pos.xy,9))-.5)/255,1);
}
