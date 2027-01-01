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
StructuredBuffer<float4> SamplesXZ : register(t5);
SamplerState ClampSampler : register(s1);
RWTexture2D<float4> BurnOut : register(u0);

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
float4 Cell(float2 p,uint layer)
{
    p=clamp(p,0,94.9999);
    uint i=layer*9216+uint(p.y)*96+uint(p.x);
    float2 f=frac(p);
    return lerp(lerp(SamplesXZ[i],SamplesXZ[i+1],f.x),lerp(SamplesXZ[i+96],SamplesXZ[i+97],f.x),f.y);
}
[numthreads(8,8,1)]
void DiskCS(uint3 id:SV_DispatchThreadID)
{
    // The lower half stores the forest-floor simulation and the upper
    // half stores four height bands of foliage emissions.
    uint layer=id.y/512;
    BurnOut[id.xy]=Cell((float2(id.x,id.y%512)+.5)*(96./512)-.5,layer);
}
float4 Fetch(float2 xz)
{
    float2 uv=clamp(xz/96+.5,.5/512,1-.5/512);
    return Field.SampleLevel(ClampSampler,uv*float2(1,.5),0)*saturate(48-max(abs(xz.x),abs(xz.y)));
}
float4 Canopy(float2 xz)
{
    float2 uv=clamp(xz/96+.5,.5/512,1-.5/512);
    return Field.SampleLevel(ClampSampler,uv*float2(1,.5)+float2(0,.5),0)*saturate(48-max(abs(xz.x),abs(xz.y)));
}
float Rain(){return smoothstep(34,37,Time)*(1-.64*smoothstep(41,48,Time));}
float Flash()
{
    if(Flags&1)return 0;
    float v=Time-5;
    return v<0?0:exp(-v*9)+.56*exp(-abs(v-.17)*35)+.32*exp(-abs(Time-34.5)*14);
}
#include "Stone.hlsli"
#include "Needle.hlsli"

// Use the same cutout test for camera rays, shadows and wet reflections.
// The forest is one BLAS. Force candidate reporting even on opaque geometry.
bool AcceptSurface(uint index,float2 bary,float distanceToHit)
{
    uint material=Mesh[index*3].material;
    if(material!=11 && material!=20)return true;
    if(!KeepFuel(bary,index))return false;
    if(material!=20)return true;
    return KeepNeedle(bary,index,distanceToHit);
}
float Visible(float3 p,float3 d,float limit)
{
    RayDesc ray={p,.004,d,limit};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed())
    {
        if(q.CandidateType()==CANDIDATE_NON_OPAQUE_TRIANGLE &&
           AcceptSurface(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics(),q.CandidateTriangleRayT()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT ? 0:1;
}
#include "Weather.hlsli"

// Each patch has its own orientation. Offset overlapping layers to break
// the cell boundaries and fade subpixel litter before it starts to shimmer.
float2 Duff(float2 p,float seed)
{
    float2 cell=floor(p);
    float h=Hash(float3(cell,seed));
    float2 q=frac(p)-.5+.16*(float2(frac(h*31),frac(h*53))-.5);
    float a=h*6.283185;
    float2 axis=float2(cos(a),sin(a));
    float2 uv=float2(dot(q,axis),dot(q,float2(-axis.y,axis.x)));
    float twig=1-smoothstep(.014,.045,abs(uv.y+.007*sin(8*uv.x))+.77*max(0,abs(uv.x)-.36));
    float stone=1-smoothstep(.076,.12,length(uv*float2(.77,1.21)));
    return h<.74?float2(twig,0):float2(0,stone);
}

float3 ST2084(float3 nits);
#include "Rain.hlsli"

float3 Light(float3 d,float2 jitter,out float depth)
{
    RayDesc ray={Eye,.035,d,1450};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed())
    {
        if(q.CandidateType()==CANDIDATE_NON_OPAQUE_TRIANGLE &&
           AcceptSurface(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics(),q.CandidateTriangleRayT()))
            q.CommitNonOpaqueTriangleHit();
    }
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
    if(id==18)return float3(45,7,.28);
    float4 fire=Fetch(p.xz);
    float wet=saturate(((Flags&1)?smoothstep(34,40,Time):fire.w)*Rain());
    float grain=Noise(p*float3(3,1,3))+.4*Noise(11*p);
    float closeDetail=1-smoothstep(12,45,depth);
    float film=0;
    if(id==0)
    {
        float moss=Noise(p*.31)+.27*grain;
        float litter=Noise(p*float3(12,2,20));
        float3 soil=lerp(float3(.074,.028,.015),float3(.27,.146,.061),litter);
        base=lerp(soil,float3(.135,.208,.041),smoothstep(.42,.88,moss));
        float ridge=smoothstep(38,55,length(p.xz));
        float strata=Noise(float3(p.x*.6,p.y*3.1,p.z*.61)+grain);
        base=lerp(base,lerp(float3(.065,.085,.104),float3(.234,.212,.177),strata),ridge);
        base*=.12+grain*1.31;
        if(depth<23)
        {
            float2 debris=Duff(p.xz*4.6,2)+Duff(p.zx*5.4+2.1,4)+Duff(p.xz*6.6-.26,13);
            debris=saturate(debris)*(1-smoothstep(8,23,depth));
            base=lerp(base,float3(.32,.165,.044)*(.35+grain),debris.x);
            base=lerp(base,float3(.164,.153,.129)*(.21+litter),debris.y);
        }
        float ash=smoothstep(.46,.79,litter+.16*grain);
        base=lerp(base,lerp(float3(.012,.009,.008),float3(.092,.088,.085),ash)*grain,fire.y);
        film=saturate((.37*wet+Puddle(p))*smoothstep(.84,.98,n.y));
        float2 ripples=0;
        if(film>.01 && closeDetail>0)
            ripples=ImpactWaves(p);
        float2 slope=float2(grain-.7,Noise(p*3)-.5)*.41;
        slope+=closeDetail*float2(litter-.5,strata-.5)*.19;
        n=normalize(lerp(n,float3(0,1,0),film*.65)+float3(slope.x,0,slope.y)*(1-.88*film)
                    +float3(ripples.x,0,ripples.y)*.65*closeDetail*film);
    }
    if(id==10)
    {
        // Trunk and branch texture follows the wood axis as a tree tips.
        float3 axis=b.p-a.p;
        float3 other=c.p-a.p;
        axis=dot(axis,axis)>dot(other,other)?axis:other;
        axis*=rsqrt(max(1e-12,dot(axis,axis)));
        float3 tangent=cross(n,axis);
        float2 local=float2(dot(p-a.p,tangent),dot(p-a.p,axis));
        float grooves=Noise(float3(local*float2(24,3.8),2));
        float fissure=smoothstep(.21,.49,grooves+.08*grain);
        base*=lerp(.86,.19+fissure*(.56+grain*.53),closeDetail);
        n=normalize(n+tangent*(grooves-.5)*.62*closeDetail);
    }
    if(id==19)base=Stone(p,n,base,wet,depth);
    if(id==21)
        return base*(.52+abs(dot(n,l))*.74)+fire.x*float3(.19,.056,.012);
    float ember=0;
    if(id==11)
    {
        float3 weights=float3(1-f.x-f.y,f);
        base=pow(NeedleRGB(a.tint)*weights.x+NeedleRGB(b.tint)*f.x+NeedleRGB(c.tint)*f.y,2.2);
    }
    if(id==20)base=NeedleTint(a,b,c,f)*(.73+grain*.52);
    if(id==11)
    {
        // A lighter outer flush and cool interior lift the new shoots.
        float tip=saturate(.16+.62*Noise(p*1.62)+.22*grain);
        base*=lerp(float3(.61,.74,.69),float3(1.54,1.38,.82),tip)*(.73+grain*.52);
    }
    if(id==11 || id==20)base=FuelSurface(a,b,c,f,index,base,ember);
    float occ=1;
    if(!(Flags&64))occ=Visible(o,l,120);
    float trans=1;
    if(!(Flags&2))
    {
        float tau=0;
        [unroll]for(int k=0;k<6;k++)
        {
            float3 w=p+l*(k*4+1);
            tau+=Fetch(w.xz-float2(max(0,w.y)*.36,0)).z;
        }
        trans=exp(-tau*.94);
    }
    float3 direct=float3(3.5,2.42,1.27)*trans*occ*(1-.87*Rain());
    float3 ambient=lerp(float3(.17,.23,.3),float3(.54,.74,.9),saturate(.5+.5*n.y))*(.38+.62*trans);
    if(!(Flags&64) && depth<50)
    {
        // Short skylight visibility adds contact shadows under the boughs.
        float3 probe=normalize(n+float3(jitter.x*.59,.68,jitter.y*.59));
        ambient*=.55+.45*Visible(o,probe,2.6);
    }
    float3 diffuse=(ambient+direct*saturate(dot(n,l)))*(1-.41*wet);
    if(id==11 || id==20)
    {
        float rim=pow(saturate(dot(d,l)),6);
        diffuse+=direct*float3(1.04,.84,.46)*(.19+.68*saturate(-dot(n,l))+.78*rim);
    }
    float proximity=fire.x+.28*(Fetch(p.xz+float2(2,0)).x+Fetch(p.xz-float2(2,0)).x);
    diffuse+=float3(6,1.1,.11)*proximity*(.58+Noise(p*.82-Time*3));
    float charGlow=fire.y*(1-fire.w)*smoothstep(.76,.98,grain)*saturate(1.8-p.y*.3)*(1-smoothstep(36,41,Time));
    float3 stormLight=0;
    if(Flash()>.002)
    {
        float3 bolt=(Time<30?float3(-10,12,0):float3(50,20,64))-p;
        float dist=max(.01,length(bolt));
        float3 dir=bolt/dist;
        float clear=(Flags&64)?1:Visible(o,dir,max(.005,dist-.35));
        float energy=Time<30?850/(16+dist*dist):6;
        stormLight=float3(.61,.86,1.46)*Flash()*(.86+energy*clear*(.21+saturate(dot(dir,n))));
    }
    float3 col=base*(diffuse+stormLight)+float3(.82,.08,.006)*charGlow;
    // A thin incandescent front travels across each leaf and grass blade.
    if(ember>0)
    {
        float flicker=Noise(p*float3(8,3,8)-float3(Time,Time*4,0));
        float edge=saturate(ember*(.6+flicker));
        col+=edge*float3(3.8,.39,.018)+edge*edge*float3(2.6,1.42,.14);
    }
    float fresnel=pow(1-saturate(-dot(d,n)),4);
    if(wet>.001)
    {
        float3 mirror=reflect(d,n);
        float3 reflection=Sky(mirror);
        // Shelter wet ground from the sky where a reflected ray meets
        // branches, fallen trunks or the ridge. Keep a dim skylight floor.
        if(film>.015 && mirror.y>0)
            reflection*=lerp(1,.14+.86*Visible(o,mirror,78),film);
        col+=wet*(.045+.48*fresnel)*reflection*saturate(n.y);
    }
    col+=direct*(.04+.36*wet)*pow(saturate(dot(n,normalize(l-d))),32);
    col+=film*float3(.25,.37,.48)*(.045+.12*fresnel);
    return Atmosphere(col,d,depth,trans);
}

// Stratified eye-ray integration. The tilted column samples a source nearer
// the windward edge with height. Local extinction also shadows surface light.
float3 Plume(float3 d,float depth,float3 surface,float jitter)
{
    float3 sum=0;
    float throughput=1;
    // Restrict distant free-flight rays to the part crossing the smoke.
    float3 inv=rcp(lerp(-1,1,step(0,d))*max(abs(d),.000001));
    float3 a=(float3(-48,-1,-48)-Eye)*inv;
    float3 b=(float3(59,33,48)-Eye)*inv;
    float3 lo=min(a,b),hi=max(a,b);
    float start=max(0,max(lo.x,max(lo.y,lo.z)));
    float end=min(depth,min(hi.x,min(hi.y,hi.z)));
    if(start>=end)return surface;
    float stepLen=(end-start)/48;
    [loop]for(int i=0;i<48 && throughput>.012;i++)
    {
        float3 p=Eye+d*(start+(i+jitter)*stepLen);
        float h=max(0,p.y);
        if(h>33||p.y< -1)continue;
        float2 xz=p.xz-float2(h*.32,0);
        float4 src=Fetch(xz);
        // Keep the first tongue attached to the branch. Taller billows
        // sample the windward cells as the column rolls away from the limb.
        float4 release=Canopy(p.xz-float2(max(0,h-6)*.19,0));
        float4 riseFrom=h-float4(.35,3.8,7.6,11.7);
        float active=saturate(dot(release,saturate(1-abs(riseFrom-.6)*float4(.74,.35,.35,.32))));
        float plume=saturate(dot(release,smoothstep(-.25,1.6,riseFrom)*exp(-.095*max(0,riseFrom))));
        if(src.x+src.z+active+plume<.003)continue;
        float3 w=p*float3(.57,.31,.57)-float3(Time*.94*Wind,Time*1.75,0);
        float billow=Noise(w*.46);
        float detail=Noise(w+billow*2.8);
        float eddy=Noise(w*1.86+float3(detail,billow,detail)*2.74);
        float swirl=.51*billow+.34*detail+.15*eddy;
        // Tall fuel stops at the clearing. The low grass carries a shallow,
        // short-lived front without supporting a crown-fire column.
        float forest=smoothstep(-3.8,-.8,p.z+billow*2);

        float smoke=(Flags&2)?0:src.z*forest*smoothstep(.23,.76,swirl)*smoothstep(1,8,h)*(1-smoothstep(14,32,h));
        float carbon=(Flags&2)?0:plume*smoothstep(.26,.66,swirl+.19*(eddy-.5))*(1-smoothstep(17,29,h));
        smoke+=carbon*1.65;
        float heat=0;
        if(h<16 && src.x+active>.004)
        {
            float tongue=Noise(w*float3(3.05,1.68,3.05)+detail*2.64+eddy);
            float f=.55*detail+.22*tongue+.23*billow;
            float lick=Noise(w*5.16+float3(tongue*2,detail*3,0));
            float profile=lerp(.09,1,forest)*saturate(1.5-h*.096);
            float localHeight=max(0,p.y-.48*sin(p.x*.19+p.z*.13)-.36*cos(p.z*.43-p.x*.09));
            float rise=lerp(localHeight*.68,h*.033,forest);
            heat=src.x*profile*smoothstep(.34,.68,f+.26*(lick-.5)+.09*(eddy-.5)-rise);
            // Thin flame sheets follow the current release band instead
            // of obscuring the entire carbonizing crown behind a bright wall.
            heat=heat*(.85-.42*forest)+.94*active*smoothstep(.38,.70,f+.34*(lick-.5));
            heat*=smoothstep(3,9,start+(i+jitter)*stepLen)*smoothstep(5,5.86,Time);
        }
        float extinction=heat*.91+smoke*.48;
        float opacity=1-exp(-stepLen*extinction);
        float3 soot=lerp(float3(.052,.044,.041),float3(.49,.475,.44),saturate(1-smoothstep(.21,.55,swirl)+Rain()*.39));
        // Warm scattering on the fire-facing side, cool rim at the top.
        soot+=src.x*float3(1.42,.31,.06)*exp(-h*.13)*(.34+eddy);
        soot+=float3(.27,.23,.19)*smoothstep(9,21,h)*(1-swirl)*(1-Rain());
        float dense=saturate(carbon*2.6+src.z*.71)*smoothstep(1.4,6,h)*(1-.74*Rain());
        soot=lerp(soot,float3(.012,.010,.009)*(.53+.94*eddy),dense);
        float3 flame=float3(11,1.1,.026)*heat+float3(5,6,.96)*heat*heat*heat;
        sum+=throughput*opacity*lerp(soot,flame,saturate(heat*.91/max(.0001,extinction)));
        throughput*=1-opacity;
    }
    return sum+throughput*surface;
}
float3 Storm(float3 d,float depth)
{
    float3 col=0;
    if(Time>=5 && Time<5.48 && !(Flags&1) && abs(d.z)>.01)
    {
        float t=-Eye.z/d.z;
        float3 p=Eye+t*d;
        if(t>.035 && t<depth+.6 && p.y>10.3)
        {
            float h=p.y-10.3;
            float x=p.x+10+.21*h;
            x+=min(1,h)*((Noise(float3(h*.75,3,9))-.5)*1.6+(Noise(float3(h*4,5,1))-.5)*.67+(Noise(float3(h*15,8,6))-.5)*.18);
            float bolt=abs(x);
            float fork=abs(x-max(0,4-h)*1.13);
            float light=exp(-bolt*28)*24+exp(-bolt*3.1)*3+exp(-bolt*.42);
            if(h<4)light+=exp(-fork*37)*h*1.6;
            // Each fork thins away from the conducting channel.
            [unroll]for(int branch=0;branch<5;branch++)
            {
                float rise=1.9+branch*1.53;
                float u=(rise-h)/(.9+.53*branch);
                if(u>0 && u<1)
                {
                    float side=(branch%2==0?-1:1);
                    float path=x-side*u*(1.2+branch*.56)+u*(Noise(float3(9*h,branch,5))-.5);
                    light+=exp(-abs(path)*49)*(1-u)*5.8;
                }
            }
            col+=float3(.46,.68,1)*light*Flash();
        }
    }
    return col;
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
        float f=theta+i*1.5707963;
        float depth;
        float3 col=Light(d,float2(cos(f),sin(f)),depth);
        nearest=min(nearest,depth);
        light+=max(0,Plume(d,depth,col,frac(theta+i*.25))+Storm(d,depth));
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
