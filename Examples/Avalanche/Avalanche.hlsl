cbuffer Camera : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; float Cat;
    float2 Resolution; uint Flags; uint Samples;
    float Wind, Exposure, HDR, Roll;
    float3 Sun; float Weather;
}
struct Vertex { float3 p; uint material; float3 n; uint tint; };
StructuredBuffer<Vertex> Mesh : register(t1);
RaytracingAccelerationStructure Scene : register(t2);
Texture2D<float4> Field : register(t3);
Texture2D<float4> Radiance : register(t4);
StructuredBuffer<float4> SamplesXZ : register(t5);
SamplerState ClampSampler : register(s1);
RWTexture2D<float4> SnowOut : register(u0);

float Hash(float3 p)
{
    p=frac(p*float3(.1031,.1030,.0973));
    p+=dot(p,p.yxz+33.33);
    return frac((p.x+p.y)*p.z);
}
float Noise(float3 p)
{
    float3 i=floor(p),w=frac(p);
    w=w*w*(3-2*w);
    float v=0;
    [unroll]for(int k=0;k<8;k++)
    {
        float3 corner=float3(k&1,(k>>1)&1,k>>2);
        float3 a=1-abs(w-corner);
        v+=Hash(i+corner)*a.x*a.y*a.z;
    }
    return v;
}
float4 Cell(float2 p)
{
    p=clamp(p,0,float2(99.999,179.999));
    uint i=uint(p.y)*101+uint(p.x);
    float2 f=frac(p);
    return lerp(lerp(SamplesXZ[i],SamplesXZ[i+1],f.x),lerp(SamplesXZ[i+101],SamplesXZ[i+102],f.x),f.y);
}
// Upsample the measured granular field, with the finest powder drifting downwind.
[numthreads(8,8,1)]
void DiskCS(uint3 id:SV_DispatchThreadID)
{
    float2 p=(id.xy+.5)*float2(100.0/512,180.0/1024);
    float4 raw=Cell(p);
    float powder=0;
    [unroll]for(int i=-1;i<=1;i++)
    {
        float2 q=p+float2(i,0);
        powder+=.14*(Cell(q+float2(0,1)).y+Cell(q).y)+.053333*Cell(q+float2(0,-1)).y;
    }
    SnowOut[id.xy]=float4(raw.x,lerp(raw.y,powder,.66),raw.z,raw.w);
}
float4 Fetch(float2 xz)
{
    return Field.SampleLevel(ClampSampler,xz/float2(200,360)+.5,0);
}
float3 Sky(float3 d)
{
    float e=saturate(d.y);
    float glow=pow(saturate(dot(d,normalize(Sun))),14);
    float3 sky=lerp(float3(.72,.83,.94),float3(.052,.205,.46),sqrt(e));
    float3 p=d/max(.06,d.y+.12)*2.7+float3(Time*.012*Wind,0,0);
    float cloud=Noise(p)+.5*Noise(p*2.4)+.25*Noise(p*6)+.12*Noise(p*14);
    sky=lerp(sky,float3(.99,.92,.82),smoothstep(.91-Weather*.35,1.48,cloud)*.86);
    return sky+glow*float3(1,.76,.49)*.85;
}
float Visible(float3 p,float3 d,float limit)
{
    RayDesc ray={p,.004,d,limit};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed()){}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT ? 0:1;
}
float3 Light(float3 d,float2 jitter,out float depth)
{
    RayDesc ray={Eye,.035,d,1450};
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed()){}
    depth=1450;
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT)return Sky(d);
    uint index=q.CommittedPrimitiveIndex()*3;
    Vertex a=Mesh[index],b=Mesh[index+1],c=Mesh[index+2];
    uint id=a.material;
    depth=q.CommittedRayT();
    float3 p=Eye+d*depth;
    float2 f=q.CommittedTriangleBarycentrics();
    float3 n=normalize(a.n*(1-f.x-f.y)+b.n*f.x+c.n*f.y);
    if(dot(n,d)>0)n=-n;
    float3 base=pow(float3(a.tint>>16&255,a.tint>>8&255,a.tint&255)/255.,2.2);
    float3 l=normalize(Sun+.019*float3(jitter.x,0,jitter.y));
    float3 o=p+n*.023;
    float3 glint=0;
    float snow=0;
    if(id==0||id==2||id==12||id==3)
    {
        float h=Noise(p*.16)+.43*Noise(p*.52)+.16*Noise(p*1.63);
        float3 under=float3(.136,.152,.19)*(.29+h*.64);
        snow=id==2?smoothstep(.44,.67,n.y+(h-.76)*.51):
             id==0?smoothstep(.34,.68,n.y+.13*(h-.67)):1;
        float ripple=Noise(p*float3(.9,1,2)+h*3);
        float frost=Noise(p*8);
        n=normalize(n+float3(ripple-.5,0,h-.77)*.16);
        float3 ice=float3(.83,.91,.98)*(.77+.17*h+.13*ripple+.054*frost);
        if(id==0)
        {
            float outcrop=smoothstep(61,86,abs(p.x)+h*7);
            snow*=1-outcrop*smoothstep(.3,.71,1-n.y+.38*ripple);
            if(!(Flags&1))
            {
                float rift=p.z+135-1.6*sin(.22*p.x)-.8*sin(.76*p.x)+.64*(frost-.5);
                float split=(1-smoothstep(.20,.83,abs(rift)))*(1-smoothstep(42,51,abs(p.x)));
                ice*=1-.81*split*smoothstep(10.3,11.5,Time-p.x*.007);
            }
        }
        if(id==3)ice*=float3(.65,.82,.97);
        if(id==0)
        {
            float4 field=Fetch(p.xz);
            float crest=saturate(field.z*.32);
            ice*=lerp(1,float3(.78,.91,.97),crest*(.7+.3*h));
            if(!(Flags&4))
            {
                float rut=abs(abs(p.z-105)-1.25);
                ice*=1-.29*(1-smoothstep(.33,.56,rut))*(1-smoothstep(-2,.9,p.x-Cat))*(1-saturate(field.z));
            }
        }
        base=lerp(under,ice,snow);
        float crystals=pow(saturate(frost*1.12),30)*saturate(1-depth*.024);
        glint=pow(saturate(dot(reflect(d,n),l)),11)*.26+crystals*.77;
    }
    if(id==13)base*=1.32;
    if(id==10)base*=.77+.46*Noise(p*float3(3,45,3));
    if(id==11)base*=.7+.52*Noise(p*3.8);
    if(id==16)
    {
        float3 reflected=reflect(d,n);
        float fres=pow(1-saturate(-dot(d,n)),3);
        base=base*.32+Sky(reflected)*(.12+.48*fres);
        glint=pow(saturate(dot(reflected,l)),150)*4;
    }
    if(id==13||id==14)
    {
        glint=pow(saturate(dot(reflect(d,n),l)),60)*1.5;
        base*=.86+.15*Noise((p-float3(Cat,0,105))*8);
    }
    if(id==17)return base*3.2+float3(.76,.21,.026);
    if(id==18)return base*6.5;
    float ao=1,shadow=1;
    if(!(Flags&64)&&id!=2)
    {
        float3 axis=normalize(cross(n,abs(n.y)<.9?float3(0,1,0):float3(1,0,0)));
        float3 arc=axis*jitter.x+cross(n,axis)*jitter.y;
        ao=.51+.30*Visible(o,normalize(n+arc*1.53),2.4)+.19*Visible(o,normalize(n-arc*2),.89);
        if(dot(l,n)>0)shadow=Visible(o,l,158);
    }
    float3 ambient=(float3(.17,.264,.43)*(.52+.55*saturate(n.y))+.045)*ao;
    float3 sun=float3(1.6,1.21,.82)*shadow*(1-.67*Weather);
    float3 col=base*ambient+sun*(base*saturate(dot(l,n))+.45*glint);
    col+=snow*float3(.053,.101,.144)*pow(1-saturate(dot(-d,n)),3)*ao;
    float haze=1-exp(-max(0,depth-25)*(.0011+.0016*Weather));
    return lerp(col,float3(.52,.661,.87),haze);
}
// Integrate only the portion of the viewing ray in front of the first opaque surface.
float3 Plume(float3 d,float depth,float3 surface,float jitter)
{
    if((Flags&3)||Time<10.95)return surface;
    float3 inv=rcp(d+1e-7);
    float3 a=(float3(-86,-7,-160)-Eye)*inv,b=(float3(86,176,154)-Eye)*inv;
    float3 lo=min(a,b),hi=max(a,b);
    float enter=max(0,max(lo.x,max(lo.y,lo.z)));
    float leave=min(depth,min(hi.x,min(hi.y,hi.z)));
    if(leave<=enter)return surface;
    float stepLen=(leave-enter)/54;
    float through=1;
    float3 light=0;
    [loop]for(int j=0;j<54 && through>.009;j++)
    {
        float3 p=Eye+d*(enter+(j+jitter)*stepLen);
        float4 local=Fetch(p.xz);
        float dy=max(0,p.y-local.x);
        if(dy>34||local.y<.002)continue;
        float3 v=p*float3(.076,.11,.065)-Time*float3(.11*Wind,.22,.41);
        float swirl=Noise(v);
        float tuft=Noise(v*2.6+swirl*1.92);
        float cloud=.60*swirl+.29*tuft+.11*Noise(v*6.3);
        float top=(1.25+22*sqrt(saturate(local.y)))*(.27+1.16*cloud);
        float density=local.y*(1-smoothstep(.08,1,dy/top))*smoothstep(.19,.67,cloud+.21*(1-dy/top));
        float k=1-exp(-stepLen*density*.135);
        float cover=Fetch(p.xz+Sun.xz*7).y;
        float edge=saturate(.17+.73*dy/top+.53*(tuft-.5)+.36*(1-cover));
        float3 scatter=lerp(float3(.13,.206,.34),float3(1.24,1.25,1.22),edge);
        light+=through*k*scatter;
        through*=1-k;
    }
    return light+surface*through;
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
    float theta=6.283185*Hash(float3(floor(s.pos.xy),1));
    [loop] for(uint i=0;i<Samples;i++)
    {
        float2 sub=Samples==1?0:float2(i==0?-.375:i==1?.125:i==2?.375:-.125,
                                      i==0?-.125:i==1?-.375:i==2?.125:.375);
        float2 v=(s.uv+sub/Resolution)*2-1;
        float3 d=normalize(Forward+TanHalf*(v.x*Aspect*Right-v.y*Up));
        float f=theta+i*1.5707963;
        float depth;
        float3 col=Light(d,float2(cos(f),sin(f)),depth);
        light+=max(0,Plume(d,depth,col,frac(theta+i*.25)));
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
    col*=(.60*Exposure)*(1-.54*dot(e,e));
    if(HDR!=0)
    {
        float3 nits=1000*col/(col+4);
        if(HDR==2)return float4(nits/80,1);
        float3 rec2020=mul(float3x3(.627404,.329283,.043313,.069097,.919540,.011363,.016391,.088013,.895596),nits);
        return float4(ST2084(rec2020),1);
    }
    col=col/(1+.09*col);
    col=col*(2.51*col+.03)/(col*(2.43*col+.59)+.14);
    return float4(pow(saturate(col),1/2.2)+(Hash(float3(s.pos.xy,9))-.5)/255,1);
}
