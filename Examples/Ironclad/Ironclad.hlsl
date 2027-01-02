cbuffer Camera : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; float Charge;
    float2 Resolution; uint Flags; uint Samples;
    float Wind, Exposure, HDR, Roll;
    float3 Sun; float Weather;
    float4 Thermal;  // Heat, melt fraction, steam pressure and vapour fraction.
    float4 Wave;     // Acoustic radius (m), pressure signal, condensate radius (m), reserved.
}
struct Vertex { float3 p; uint material; float3 n; uint tint; };
StructuredBuffer<Vertex> Mesh : register(t1);
RaytracingAccelerationStructure Scene : register(t2);
Texture2D<float4> Field : register(t3);
Texture2D<float4> Radiance : register(t4);
StructuredBuffer<float4> SamplesXZ : register(t5);
SamplerState ClampSampler : register(s1);
RWTexture2D<float4> FloorOut : register(u0);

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

[numthreads(8,8,1)]
void DiskCS(uint3 id:SV_DispatchThreadID)
{
    float2 p=(id.xy+.5)*float2(100.0/512,180.0/1024);
    float4 raw=Cell(p);
    float2 slope=float2(Cell(p+float2(.5,0)).x-Cell(p-float2(.5,0)).x,
                        Cell(p+float2(0,.5)).x-Cell(p-float2(0,.5)).x);
    FloorOut[id.xy]=float4(raw.xy,slope);
}
float Pulse(float dt,float decay)
{
    return dt<0 ? 0:exp(-dt*decay);
}
static const float3 Emitter=float3(-8,13,42);
static const float3 Hub=float3(0,10,12.4);
float3 Mark(float hit)
{
    return hit==26 ? float3(3.6,10.9,11.88) : hit==31 ? float3(.48,10.36,12.87) : Hub;
}
float4 Cutter()
{
    if(Flags&9)return 0;
    float hit=Time<29 ? 26 : Time<34 ? 31 : 36;
    float dt=Time-hit;
    float power=smoothstep(-.32,-.305,dt)*(1-smoothstep(.055,.09,dt));
    if(power<=0)return 0;

    // Find the actual cut on moving armour once per pixel, before camera supersampling.
    float3 axis=Mark(hit)-Emitter;
    RayDesc ray={Emitter,.01,normalize(axis),length(axis)+1.5};
    // Already ejected sparks and molten drops must not move the cutting spot.
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed())
    {
        if(q.CandidateType()==CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint id=Mesh[q.CandidatePrimitiveIndex()*3].material;
            if(id!=18&&id!=21)q.CommitNonOpaqueTriangleHit();
        }
    }
    float t=length(axis);
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT)t=q.CommittedRayT();
    return float4(Emitter+ray.Direction*t,power);
}
float3 Beam(float3 d,float depth,float4 cut)
{
    if(cut.w<=0)return 0;
    // Closest points on the finite beam and the visible part of the camera ray.
    float3 offset=cut.xyz-Eye;
    float3 axis=normalize(Emitter-cut.xyz);
    float extent=length(Emitter-cut.xyz);
    float cosine=dot(axis,d);
    float along=clamp((dot(offset,d)*cosine-dot(offset,axis))/max(.000001,1-cosine*cosine),0,extent);
    float t=clamp(dot(offset,d)+along*cosine,.035,depth);
    along=clamp(dot(d*t-offset,axis),0,extent);
    float3 separation=offset+along*axis-d*t;
    float r2=dot(separation,separation);
    if(r2>.48)return 0;
    float footprint=t*TanHalf/Resolution.y;
    float width2=.00016+footprint*footprint;
    float core=exp(-r2/width2)*sqrt(.00016/width2);
    float ruby=exp(-r2*430);
    float haze=(Flags&128)?0:exp(-r2*24)*(.22+.42*Weather);
    float3 light=float3(9,16,32)*core+float3(8,.018,.067)*(ruby+.22*haze);
    return cut.w*light*exp(-t*(.007+.018*Weather));
}
float3 Sky(float3 d)
{
    return lerp(float3(.036,.058,.084),float3(3.8,6.7,10),smoothstep(-.2,.7,d.y));
}
float Visible(float3 p,float3 d,float limit)
{
    RayDesc ray={p,.004,d,limit};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(Scene,0,255,ray);
    while(q.Proceed()){}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT ? 0:1;
}
// Match PoseAt's pitch and drop so the hot stator falls with the chassis.
float3 Furnace(float3 p,uint id,float grit)
{
    float melt=saturate(4*Thermal.y);
    float heat=Thermal.x*Thermal.x;
    float fall=smoothstep(39.18,41.73,Time);
    float s,c;
    sincos(1.435*fall,s,c);
    float3 v=p-float3(0,6.65-4.48*fall,10.5);
    float3 q=float3(v.x,v.y*c+v.z*s-3.35,v.z*c-v.y*s-1.66);
    float r=length(q.xy);
    float3 glow=0;
    if(id==20)
    {
        // The exposed winding heats from blue-white to cherry red, then straw.
        float3 coil=lerp(float3(.22,1.85,3.4),float3(3.4,.11,.012),smoothstep(.33,.96,heat));
        glow=lerp(coil,float3(9,3.2,.46),melt*melt)*(.43+.86*grit+.26*Thermal.z);
    }
    if(r>2.7||abs(q.z)>1.8||heat==0)return glow;

    // A streak of liquid runs down each groove. The crust breaks up at its advancing edge.
    float field=Noise(q*6.3);
    float x=q.x+.046*(field-.5);
    float run=Noise(float3(x*14,0,7));
    float down=-q.y-sqrt(saturate(.94-x*x));
    float head=(melt*1.3+.1)*smoothstep(.38,.86,run);
    float film=smoothstep(-.22,.16,down)*(1-smoothstep(head-.12,head+.02,down));
    film*=smoothstep(.39,.72,run)*(1-smoothstep(.87,1.04,abs(x)));
    film*=smoothstep(.18,.6,Noise(float3(x*8,q.y*3+Time*3,2)));
    float slag=abs(r-.99+.13*(field-.5)+.064*(grit-.5));
    float lip=1-smoothstep(.025,.135+melt*.21,slag);
    float face=1-smoothstep(.31,.66,abs(q.z));
    float liquid=face*max(lip*(.15+.78*field+.22*grit),film*melt);
    float intensity=heat*heat*(.36+1.3*melt)*liquid;
    glow+=float3(5,.54,.026)*intensity+float3(2,2,.42)*intensity*intensity;
    return glow+float3(.74,.066,.008)*heat*face*exp(-abs(r-1.12)*2.4);
}
float3 Spill(float3 p,float3 n,float3 base,float3 source,float3 intensity)
{
    float3 v=source-p;
    float range=length(v);
    float facing=saturate(dot(n,v)/max(.001,range));
    float vis=1;
    if(!(Flags&64)&&facing>0&&range>.19)
        vis=Visible(p+n*.008,v/range,range-.16);
    return intensity*(.042+vis*facing)*(base+.058)/(1+range*range);
}
float3 Damage(float3 p,float3 n,float3 base,uint id,float grit,float4 cut)
{
    if(Flags&9)return 0;
    if(id==21)return base*(4+.7*grit);
    float3 glow=Furnace(p,id,grit);
    if(cut.w>0)
    {
        float3 v=p-cut.xyz;
        float r2=dot(v,v);
        glow+=cut.w*(float3(54,39,26)*exp(-r2*180)+float3(10,.34,.028)*exp(-r2*19));
        float3 source=cut.xyz+normalize(Emitter-cut.xyz)*.29;
        glow+=Spill(p,n,base,source,float3(34,.37,.68)*cut.w);
    }
    if(Time<26)return glow;
    float hit=Time<31?26:Time<36?31:36;
    float3 target=Mark(hit);
    float flash=Pulse(Time-hit,5);
    if(flash>.006)
    {
        glow+=Spill(p,n,base,target+float3(0,0,.56),float3(84,26,4)*flash);
        float lip=abs(length((p-target)*float3(1,1,.58))-(hit==26?.76:1.23)+.22*(grit-.5));
        glow+=float3(7,1.3,.06)*sqrt(flash)*(1-smoothstep(.04,.19,lip));
    }
    if(Time>=31&&Time<39)
    {
        float3 flux=lerp(float3(.4,3,5),float3(12,1.4,.08),Thermal.x);
        glow+=Spill(p,n,base,Hub+float3(0,0,.4),flux*(Charge+3*Thermal.y));
    }
    if(Wave.y>.003)
        glow+=Spill(p,n,base,Hub+float3(0,0,1.2),float3(510,279,145)*Wave.y*Wave.y);
    return glow;
}
float3 Light(float3 d,float2 jitter,float4 cut,out float depth)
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

    float3 o=p+n*.008;
    float3 cool=float3(.50,.77,1);
    float3 warm=float3(1,.46,.17);
    float grit=Noise(p*27);
    float age=Noise(p*2.5);
    float pits=Noise(p*133);
    base*=.66+.35*age+.25*grit+.17*pits;
    float gloss=id==14?.78:id==13?.46:id==16?.89:.24;
    if(id==19 && abs(p.y)<.5)
    {
        float4 press=Field.SampleLevel(ClampSampler,p.xz/float2(20,36)+.5,0);
        float2 seam=abs(frac((p.xz+.03)/3)-.5);
        base*=.47+.6*smoothstep(.001,.006,min(seam.x,seam.y));
        float lane=abs(abs(p.x)-4.6);
        float paint=max(1-smoothstep(.045,.055,abs(lane-.54)),
            (1-smoothstep(.35,.36,lane))*step(.48,frac(p.z*.69+abs(p.x)*.88)));
        base=lerp(base,float3(.78,.40,.034),paint*smoothstep(.22,.51,grit));
        float cracks=abs(Noise(float3(p.xz*6,1))-.5);
        base*=1-.74*saturate(press.y*6)*(1-smoothstep(.01,.07,cracks));
        n=normalize(n-float3(press.z,0,press.w)*1.1);
        gloss=.17+.55*smoothstep(.4,.85,age);
    }
    float3 delta=float3(-4,23,p.z+5)-p;
    float3 l=normalize(delta+float3(jitter.x,0,jitter.y)*.24);
    float vis=(Flags&64)?1:Visible(o,l,length(delta));
    float3 key=cool*(.11+2.6*max(0,dot(n,l))*vis);
    float3 side=normalize(float3(12,10,-5)-float3(p.xy,1));
    float3 fill=warm*(.064+1.17*saturate(dot(n,side)));
    float3 r=reflect(d,n);
    float fres=pow(1-saturate(-dot(n,d)),4);
    float3 bands=cool*pow(saturate(dot(r,l)),24)*vis*2+
                 warm*pow(saturate(dot(r,side)),30)*1.3;
    bands+=cool*.6*smoothstep(.82,.99,r.y);
    float3 spec=bands*(gloss+fres)*(.45+.7*grit);
    float3 rim=cool*fres*.29;
    float3 col=base*(key+fill+float3(.072,.094,.13))+spec+rim;
    if(id==17||id==18)col+=base*(id==17?2.5:7);
    if(id==20&&(Flags&9))col+=base*3.4;
    if(id==20||Time>=25.68)col+=Damage(p,n,base,id,grit,cut);
    return lerp(col,float3(.088,.14,.19),1-exp(-depth*(.007+.018*Weather)));
}
// The interval through an ellipsoid, clipped to the nearest visible surface.
float2 Span(float3 d,float depth,float3 center,float3 radii)
{
    float3 v=(center-Eye)/radii;
    float3 ray=d/radii;
    float inv=rcp(dot(ray,ray));
    float along=dot(v,ray)*inv;
    float det=(1-dot(v,v))*inv+along*along;
    float h=sqrt(max(det,0));
    float2 span=float2(max(0,along-h),min(depth,along+h));
    return span.y>span.x ? span : float2(depth,0);
}
float3 Shock(float3 d,float depth,float3 col)
{
    // At 343 m/s the thin shell crosses the close shot in a handful of frames.
    // Integrate the chord analytically so a march can't skip the pressure front.
    if(Wave.x<=0||Wave.x>90)return col;
    float2 outer=Span(d,depth,Hub,Wave.x);
    float2 inner=Span(d,depth,Hub,max(.01,Wave.x-.17-.007*Wave.x));
    float chord=max(0,outer.y-outer.x)-max(0,inner.y-inner.x);
    float opacity=1-exp(-max(0,chord)*.31*Wave.y/(1+.062*Wave.x));
    return lerp(col,float3(1.66,1.96,2.19),opacity);
}
float3 Rupture(float3 d,float depth,float3 col,float jitter)
{
    float age=Time-39;
    float radius=.93+.92*Wave.z;
    float3 center=Hub+float3(.36*Wind*age,1.48*age,.16*Wave.z);
    float3 radii=radius*float3(1,.84,1);
    float2 steam=Span(d,depth,center,radii*1.19);

    // Grit lifted at deck level rolls outwards, followed by the falling chassis.
    float sweep=15*(1-exp(-.92*age));
    float height=.6+2.4*smoothstep(0,2.7,age);
    float3 deck=float3(.26*Wind*age,.08,12.4);
    float2 dust=Span(d,depth,deck,float3(sweep+1.8,height,sweep+1.8));
    float start=min(steam.x,dust.x),endT=max(steam.y,dust.y);
    if(start>=endT)return Shock(d,depth,col);
    float stride=(endT-start)/54;
    float tr=1;
    float3 sum=0;
    float flash=Wave.y*Wave.y;
    float steamMass=(.66*Wave.y+Thermal.w)*2.6/(1+.84*age);
    float dustMass=smoothstep(.06,.46,age)*exp(-.67*max(0,age-1.6));
    float collapse=smoothstep(2.05,2.44,age)*exp(-.84*max(0,age-2.5));
    [loop]for(int i=0;i<54&&tr>.012;i++)
    {
        float t=start+(i+jitter)*stride;
        float3 p=Eye+d*t;
        float density=0;
        float3 lit=0;
        if(t>=steam.x&&t<=steam.y)
        {
            // Stretch the eddies during expansion, then let their undersides roll inwards.
            float3 v=(p-center)/radii;
            float3 u=v*(2.4+.33*radius);
            u.xz*=1-.32*v.y;
            u.y+=.94*dot(v.xz,v.xz)-.51*age;
            float billow=Noise(u);
            float f=.59*billow+.28*Noise(u.zxy*2.3+billow)+.13*Noise(u.yzx*5.1);
            float h=length(v)+.63*(.5-f);
            float body=(1-smoothstep(.68,1.06,h))*smoothstep(.22,.68,f);
            float rim=1-smoothstep(.016,.135,abs(h-.87));
            density=steamMass*(body+.72*rim*exp(-.86*age));
            float lightSide=saturate(.42+.42*dot(v,Sun)+1.64*(billow-Noise(u+.46*Sun)));
            lit=lerp(float3(.056,.061,.069),float3(.85,.99,1.13),lightSide);
            lit+=float3(.59,.66,.71)*rim*exp(-1.7*age);
            lit+=float3(24,13,6)*flash*saturate(1.21-h);
        }
        else if(t>=dust.x&&t<=dust.y)
        {
            float3 v=p-deck;
            float radial=length(v.xz);
            float3 u=float3(v.x,v.y*1.46-age,v.z)*.62;
            u.xz-=v.xz*(.38*sweep/max(.1,radial));
            float f=.68*Noise(u)+.32*Noise(u.zxy*2.8);
            float roll=abs(radial-sweep*.81+1.6*(f-.5));
            float wake=1-smoothstep(.6,3.7,roll);
            float debris=1-smoothstep(.7,3.9,abs(radial-2.4*max(0,age-2.1)));
            density=(dustMass*wake+collapse*debris)*smoothstep(.22,.73,f);
            density*=1-smoothstep(.12,.89,p.y/height+.26*(.5-f));
            lit=lerp(float3(.056,.043,.033),float3(.52,.43,.34),saturate(.24+p.y/height+f-.48));
        }
        float a=1-exp(-density*stride);
        sum+=lit*tr*a;
        tr*=1-a;
    }
    return Shock(d,depth,col*tr+sum);
}
float3 Plume(float3 d,float depth,float3 col,float jitter)
{
    if((Flags&3)||Time<10||(Time>=26&&(Flags&8)))return col;
    if(Time>=39)return Rupture(d,depth,col,jitter);
    float t=Time;
    float hit=t<31?26:t<36?31:36;
    float age=max(0,t-hit);
    float burst=Pulse(t-hit,6);
    float strength=.84*exp(-age*1.47);
    float radius=1.04+age*.79;
    float3 center=Mark(hit)+float3(.26*Wind,1.62,.41)*age;
    if(t<26)
    {
        int k=(int)floor((t-10)/2);
        age=t-10-k*2;
        center=float3((k%2)?-1.65:1.65,.16+age*.45,-9+k*3);
        radius=1.45+age*2;
        strength=.84*exp(-age*1.6);
    }
    float2 span=Span(d,depth,center,radius*1.36);
    if(t>=36)
    {
        float2 vents=Span(d,depth,Hub+float3(0,1,0),float3(2.4,2.7,1.38));
        span=float2(min(span.x,vents.x),max(span.y,vents.y));
    }
    float nearT=span.x,farT=span.y;
    if(farT<=nearT)return col;
    float stepLen=(farT-nearT)/38;
    float tr=1;
    float3 sum=0;
    [loop]for(int j=0;j<38;j++)
    {
        float3 p=Eye+d*(nearT+(j+jitter)*stepLen);
        float3 v=(p-center)/radius;
        if(t<26)v.y*=3.3;
        float3 u=(p-float3(.3*Wind,1.82,.2)*t)*.74;
        float f=Noise(u)+.51*Noise(u*2.34)+.24*Noise(u*5);
        float h=length(v)+.42*(.84-f);
        float density=smoothstep(.42,1.22,f)*(1-smoothstep(.34,1.07,h))*strength;
        float fire=burst*pow(saturate(1.14-h),2);
        float3 lit=lerp(float3(.027,.031,.04),float3(.27,.32,.36),saturate(.45+v.y+.5*(f-1)));
        lit+=float3(12,2.84,.37)*fire;
        if(t>=36)
        {
            float3 q=p-Hub;
            float nozzle=length(float2(abs(q.x)-.91-.18*q.y,q.z-.22));
            float jet=1-smoothstep(.03,.25+.18*max(0,q.y),nozzle+.23*(.87-f));
            jet*=smoothstep(-.24,.28,q.y)*(1-smoothstep(.64,3.18,q.y));
            float vapour=jet*Thermal.w*(1+4*Thermal.z);
            lit=lerp(lit,float3(.69,.75,.84)+float3(.54,.16,.04)*Thermal.z,vapour/(density+vapour+.001));
            density+=vapour;
        }
        float a=1-exp(-stepLen*(density+fire*1.1));
        sum+=lit*tr*a;
        tr*=1-a;
    }
    return col*tr+sum;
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
    float4 cut=Cutter();
    float theta=6.283185*Hash(float3(floor(s.pos.xy),1));
    [loop] for(uint i=0;i<Samples;i++)
    {
        float2 sub=Samples==1?0:float2(i==0?-.375:i==1?.125:i==2?.375:-.125,
                                      i==0?-.125:i==1?-.375:i==2?.125:.375);
        float2 v=(s.uv+sub/Resolution)*2-1;
        float3 d=normalize(Forward+TanHalf*(v.x*Aspect*Right-v.y*Up));
        float f=theta+i*1.5707963;
        float depth;
        float3 col=Light(d,float2(cos(f),sin(f)),cut,depth);
        col+=Beam(d,depth,cut);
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
