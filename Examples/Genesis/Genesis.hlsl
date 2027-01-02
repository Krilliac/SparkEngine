cbuffer Camera : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; float Padding;
    float2 Resolution; uint Flags; uint Samples;
    float Wind, Exposure, HDR, Roll;
    float3 Sun; float Weather;
}
struct Vertex { float3 p; uint material; float3 n; uint tint; };
StructuredBuffer<Vertex> Mesh : register(t1);
RaytracingAccelerationStructure Scene : register(t2);
Texture2D<float4> Field : register(t3);
Texture2D<float4> Radiance : register(t4);
SamplerState WrapSampler : register(s0);
SamplerState ClampSampler : register(s1);
RWTexture2D<float4> Foci : register(u0);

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


float4 CloudTex(float2 uv){return Field.SampleLevel(WrapSampler,uv,0);}
#include "Planet.hlsli"

[numthreads(8,8,1)]
void AtlasCS(uint3 id:SV_DispatchThreadID)
{
    Foci[id.xy]=Atlas((id.xy+.5)/float2(512,1024));
}
float3 Pigment(uint t)
{
    return pow(float3((t>>16)&255,(t>>8)&255,t&255)/255.,2.2);
}
// Cut through billboard-like pine sheets on the branch's local axes.
// The same predicate filters primary, shadow and reflected rays.
bool Keep(uint id,float2 uv)
{
    Vertex a=Mesh[id*3];
    if(a.material!=3)return true;
    float dist=length(a.p);
    if(dist>800)return true;
    float2 st=(a.tint&0x80000000u)?uv:uv.yx;
    float x=st.x+.57*st.y, y=st.y;
    float seed=Hash(float3((a.tint & 0xffffffu)%109,(a.tint>>24)&127u,23));
    float shoot=(x-y*.24)*(8+seed*6)+seed*3;
    float taper=1-abs(frac(shoot)*2-1);
    float feather=1-abs(frac(4.75*shoot-.77*y)*2-1);
    float limit=.048+.49*taper+.34*feather;
    float fade=smoothstep(12,330,dist);
    return y < lerp(limit,1.05,fade);
}
float SunVisibility(float3 p,float3 n,float3 l,float dist)
{
    if((Flags&64)||dist>35000)return 1;
    float bias=clamp(dist*.000025,.004,.25);
    RayDesc r={p+n*bias,bias*.4,l,14000};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){
        if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?.035:1;
}

// Directional swells down to capillary ripples. The ray footprint limits
// the highest visible frequency and conserves the width of the glint.
float3 Sea(float3 d,float3 p,float depth)
{
    float2 slope=0;
    float2 axis=float2(.852,.524);
    float freq=.172;
    float amplitude=.032;
    float2 warp=9.8*float2(Noise(float3(p.xz*.023,.15*Time)),Noise(float3(.029*p.zx,.17*Time)));
    float footprint=depth/Resolution.y;
    [unroll]for(int k=0;k<9;++k){
        float a=dot(p.xz+warp*(1+.28*k),axis)*freq+1.74*sin(dot(axis.yx,p.xz)*freq*.67+.56*Time)+Time*sqrt(freq*9.81)*(.72+.28*Wind);
        slope+=axis*amplitude*cos(a+.26*sin(a))*saturate(1.65-freq*footprint);
        axis=mul(float2x2(.541,-.841,.841,.541),axis);
        amplitude*=.826;freq*=1.959;
    }
    float3 n=normalize(float3(-slope.x,1,-slope.y));
    float3 refl=reflect(d,n);refl.y=abs(refl.y);
    float3 sky=SkyReflection(refl);
    if(depth<5500 && Eye.y<600){
        RayDesc reflected={p-Eye+float3(0,.08,0),.085,refl,10500};
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(Scene,0,255,reflected);
        while(q.Proceed()){
            if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
                q.CommitNonOpaqueTriangleHit();
        }
        if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT){
            Vertex v=Mesh[3*q.CommittedPrimitiveIndex()];
            float3 reflectedLand=Pigment(v.tint)*(.42+1.4*abs(dot(v.n,normalize(Sun))));
            float visibility=(1-smoothstep(380,600,Eye.y))*(1-smoothstep(3800,5500,depth));
            sky=lerp(sky,reflectedLand,visibility*exp(-.00013*q.CommittedRayT()));
        }
    }
    float3 l=normalize(Sun);
    float vis=SunVisibility(p-Eye,n,l,depth)*CloudShadow(p);
    float fresnel=.025+.94*pow(1-saturate(dot(-d,n)),5);
    float broad=saturate(dot(reflect(d,float3(0,1,0)),l));
    float glitter=pow(saturate(dot(refl,l)),390)*6+pow(broad,85)*.42;
    float jade=Noise(float3(p.xz*.0023,1));
    float3 water=lerp(float3(.003,.03,.068),float3(.008,.161,.176),jade*jade);
    float3 col=lerp(water*(.52+vis),min(sky,3)*float3(.38,.57,.72),fresnel);
    col+=.12*water*Noise(float3(p.xz*.22,.17*Time));
    col+=float3(1,.73,.42)*vis*glitter;
    return col;
}
float3 Shade(float3 d,float3 pos,uint k,float2 uv,float distanceToHit)
{
    Vertex a=Mesh[k],b=Mesh[k+1],c=Mesh[k+2];
    float3 w=float3(1-uv.x-uv.y,uv);
    float3 albedo=Pigment(a.tint)*w.x+Pigment(b.tint)*w.y+Pigment(c.tint)*w.z;
    uint m=a.material;
    float3 p=pos+Eye;
    float3 normal=a.n*w.x+b.n*w.y+c.n*w.z;
    float3 n=normal*rsqrt(max(dot(normal,normal),1e-12));
    if(dot(n,d)>0)n=-n;
    float3 l=normalize(Sun);
    bool foliage=m>=3 && m<=5;
    float micro=0;
    if(m<=2){
        float3 st=p*(m==2?float3(9,1.6,9):float3(.83,1.2,.83));
        float stone=Noise(st*.038)+.73*Noise(st*.32);
        float nearFade=1-smoothstep(43,430,distanceToHit);
        float grain=Noise(st*8.3)+.33*Noise(st*42)-.665;
        micro=stone-.86+nearFade*grain;
        float vein=sin(p.y*3.1+stone*12+3*micro);
        albedo*=max(.27,1+micro*.68+vein*.09);
        if(m==0 && p.y>280) {
            float rock=1-smoothstep(.43,.84,n.y);
            albedo=lerp(albedo,float3(.135,.114,.092)*max(.22,.95+micro),rock*.68);
        }
        n=normalize(n+float3(grain,.18*vein,Noise(st*12)-.5)*(.05+.36*nearFade));
    }
    if(m==2){
        float furrow=abs(Noise(p*float3(27,2.6,27))-.51);
        float lichen=smoothstep(.58,.84,Noise(p*3.1)+.27*micro);
        albedo=lerp(albedo*(.54+.75*smoothstep(.015,.10,furrow)),float3(.13,.16,.068),lichen*.67);
    }
    float cloud=CloudShadow(p);
    float vis=SunVisibility(pos,n,l,distanceToHit)*cloud;
    float sky=saturate(n.y*.5+.5);
    float diffuse=saturate(dot(n,l));
    float wrap=foliage?.25:0;
    float3 direct=float3(1,.82,.57)*(3.7*vis)*(diffuse+wrap);
    float3 ambient=lerp(float3(.115,.101,.079),float3(.38,.57,.93),sky)*(.54+.46*cloud);
    float3 radiance=albedo*(ambient+direct);
    if(m==3){
        float vein=Noise(p*6)+.63*Noise(p*22);
        radiance*=.74+vein*.82;
        radiance+=albedo*(.22+vein*.36);
    }
    if(foliage){
        float transmission=saturate(-dot(n,l))*.54+pow(saturate(dot(d,l)),5);
        radiance+=albedo*float3(2.8,2.41,.91)*transmission*vis;
    }
    if(m==7||m==8||m==9){
        float3 bounce=reflect(d,n);
        float facing=pow(1-saturate(-dot(d,n)),4);
        float3 skyCol=SkyReflection(float3(bounce.x,abs(bounce.y),bounce.z));
        float3 horizon=lerp(float3(.027,.047,.062),skyCol,smoothstep(-.27,.18,bounce.y));
        radiance=lerp(radiance,horizon,(m==9?.14:.32)+facing*.56);
        radiance+=float3(1,.78,.52)*vis*12*pow(saturate(dot(bounce,l)),320);
        float2 grid=float2(abs(n.x)>.5?p.z:p.x,p.y)/float2(2.6,3.75);
        float2 seam=abs(frac(grid)-.5);
        float pane=Hash(float3(floor(grid),floor(dot(n,p)*.05)));
        float frame=smoothstep(.41,.48,max(seam.x,seam.y));
        if(m==8)radiance+=albedo*(pane>.72?2.25:.13);
        if(abs(n.y)<.45 && m!=9)
            radiance=lerp(radiance,lerp(radiance*(.47+.71*pane),albedo*.34,frame),1-smoothstep(310,1350,distanceToHit));
    }
    return radiance;
}

float3 Flight(float3 d,float jitter,out float depth)
{
    float seaT=d.y<-.00001?-Eye.y/d.y:1e8;
    float3 seaPoint=Eye+d*seaT;
    if((Flags&32)||length(seaPoint.xz)>18500)seaT=1e8;
    RayDesc r={float3(0,0,0),.047,d,min(1e6,seaT)};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){
        if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    float3 color;
    // The square page domain reaches beyond the disk of local water.
    // Give submerged outer corners back to the spherical ocean.
    bool hit=q.CommittedStatus()==COMMITTED_TRIANGLE_HIT;
    if(hit && !(Flags&32))hit=Eye.y+d.y*q.CommittedRayT()>=-.02;
    if(hit){
        depth=q.CommittedRayT();
        color=Shade(d,d*depth,q.CommittedPrimitiveIndex()*3,q.CommittedTriangleBarycentrics(),depth);
    }else if(seaT<1e7){
        depth=seaT;
        color=Sea(d,seaPoint,depth);
    }else{
        color=Planet(d,depth);
    }
    return Atmosphere(d,depth,color,jitter);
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
    float nearest=1450;
    float theta=6.283185*Hash(float3(floor(s.pos.xy),1));
    [loop] for(uint i=0;i<Samples;i++)
    {
        float2 sub=Samples==1?0:float2(i==0?-.375:i==1?.125:i==2?.375:-.125,
                                      i==0?-.125:i==1?-.375:i==2?.125:.375);
        float2 v=(s.uv+sub/Resolution)*2-1;
        float3 d=normalize(Forward+TanHalf*(v.x*Aspect*Right-v.y*Up));

        float depth;
        float3 col=Flight(d,frac(theta+.25*i),depth);
        nearest=min(nearest,depth);
        light+=max(0,col);
    }
    return float4(min(light/Samples,120),nearest);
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
    float2 e=s.uv-.5;
    col*=(lerp(.71,.39,smoothstep(1800,9600,Eye.y))*Exposure)*(1-.54*dot(e,e));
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
