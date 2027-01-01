cbuffer Camera : register(b0)
{
    float3 Eye; float Time;
    float3 Forward; float Aspect;
    float3 Right; float TanHalf;
    float3 Up; float Charge;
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
float Impact()
{
    if(Flags&9)return 0;
    return Pulse(Time-26,6)+Pulse(Time-31,5)+Pulse(Time-36,4)+4*Pulse(Time-39,2);
}
float3 Source()
{
    return Time<31?float3(3.6,10.9,11.8):float3(0,10,12.85);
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
    if(id==17||id==18||id==20)col+=base*(id==17?2.5:id==20?15:7);
    if(!(Flags&9))
    {
        float3 to=Source()-p;
        float3 hot=warm*(Impact()*47)+float3(.18,.7,1)*15*Charge*exp(-max(Time-39,0)*3);
        col+=hot*(.27+1.3*saturate(dot(n,normalize(to))))*(.11+base)/(1+dot(to,to)*.35);
        float3 target=Source();
        // Emissive sheared steel on the remaining lip of each perforation.
        float rimDist=length((p-target)*float3(1,1,.58));
        float wound=abs(rimDist-(Time<31?.76:1.28)+.22*(grit-.5));
        float cooling=Pulse(Time-(Time<31?26:Time<36?31:36),.65);
        col+=float3(8,1.4,.12)*cooling*(1-smoothstep(.04,.19,wound));

        float hit=Time<29?26:Time<34?31:36;
        float dt=Time-hit;
        if(dt<0&&dt>-.38)
        {
            float3 endpoint=hit==26?float3(3.6,10.9,11.8):float3(0,10,12.85);
            float3 v=endpoint+float3(-8,3,29)*(-dt/.38);
            float3 axis=normalize(float3(-8,3,29));
            float3 deltaV=v-Eye;
            float cosine=dot(d,axis);
            float trail=clamp((cosine*dot(deltaV,d)-dot(deltaV,axis))/max(.0001,1-cosine*cosine),0,4);
            float3 offset=deltaV+trail*axis;
            float a=clamp(dot(offset,d),0,depth);
            col+=float3(30,10,2)*exp(-length(offset-d*a)*12)*(1-.23*trail);
        }
    }
    return lerp(col,float3(.088,.14,.19),1-exp(-depth*(.007+.018*Weather)));
}
float3 Plume(float3 d,float depth,float3 col,float jitter)
{
    if(Flags&2)return col;
    float t=(Flags&1)?0:Time;
    float burst=Impact();

    float strength=0;
    float3 center=Source();
    float radius=1;
    float rise=0;
    if(t>=26 && !(Flags&8))
    {
        float a=t-(t>=39?39:t>=36?36:t>=31?31:26);
        strength=t<39?.67:1.28*exp(-max(0,a-2.1)*.58);
        radius=t<39?1.1+1.2*a:2+min(9,a*6);
        rise=a*1.65;
        center.y+=rise-(t>39?min(a*2.4,9):0);
        center.x+=rise*.24*Wind;
    }
    else if(t>=10&&t<26)
    {
        int k=(int)floor((t-10)/2);
        float age=t-10-k*2;
        center=float3((k%2)?-1.65:1.65,.16+age*.45,-9+k*3);
        radius=1.45+age*2;
        strength=.84*exp(-age*1.6);
    }
    else return col;
    float along=dot(center-Eye,d);
    float nearT=max(0,along-radius*1.45),farT=min(depth,along+radius*1.45);
    if(farT<=nearT||length(center-Eye-d*along)>radius*1.52)return col;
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
        lit+=float3(10,2.1,.14)*fire+float3(4,4,2)*max(0,fire-1);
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
