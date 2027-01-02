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

// Project a travelling wave lattice through a moving, refractive interface.
// The nearest two distorted wave cells concentrate light along their fold.
[numthreads(8,8,1)]
void CausticsCS(uint3 id:SV_DispatchThreadID)
{
    float2 uv=(id.xy+.5)/float2(512,1024);
    float2 v=uv*6.283185;
    float t=Time*(.45+.3*Wind);
    float2 p=uv*float2(9,18)+.26*sin(v.yx*float2(5,3)+t)+.129*cos(v*float2(4,6)-1.4*t);
    float a=9,b=9;
    [unroll]for(int x=-1;x<=1;++x)[unroll]for(int y=-1;y<=1;++y){
        float2 j=floor(p)+float2(x,y);
        float2 tile=round(frac(j/float2(9,18))*float2(9,18));
        float2 r=j+.5+.37*sin(float2(Hash(float3(tile,5)),Hash(float3(tile,19)))*6.28+t)-p;
        float g=dot(r,r);
        b=min(b,max(a,g)); a=min(a,g);
    }
    float edge=sqrt(b)-sqrt(a);
    Foci[id.xy]=float4(exp(-19*edge),exp(-5*edge),a,sin(v.x*3+sin(v.y*7+t)+t)*.5+.5);
}
float4 Wave(float2 p){return Field.SampleLevel(WrapSampler,p*float2(.068,.034),0);}
float3 Decode(uint t){return pow(float3(t>>16 & 255,t>>8 & 255,t & 255)/255.,2.2);}
float3 Outlet(int i){
    return i==0?float3(-6.1,-71.4,67):i==1?float3(5.4,-77.2,74.5):float3(-5.7,-80.2,82.5);
}
float Visible(float3 p,float3 l,float farT){
    if(Flags&64)return 1;
    RayDesc r={p,.012,l,farT};
    RayQuery<RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?.12:1;
}
float3 Water(float3 d,float2 jitter,out float depth)
{
    float deep=smoothstep(7,69,-Eye.y);
    float surface=d.y>.0001?-Eye.y/d.y:200;
    depth=min(105.,surface);
    RayDesc r={Eye,.045,d,max(.05,depth)};
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){}
    float3 radiance=0;
    float3 L=normalize(Sun);
    float3 lamp=normalize(Forward+.17*Up-.32*Right);
    float beam=.13+1.2*pow(saturate(dot(d,lamp)),14)+.96*pow(saturate(dot(d,normalize(Forward+.34*Right-.18*Up))),19);
    float3 sea=lerp(float3(.013,.51,.66),float3(.002,.018,.064),deep)*(.65+.55*d.y);
    float3 extinction=lerp(float3(.145,.064,.046),float3(.085,.052,.047),deep)*(1+Weather*.48);
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT){
        depth=q.CommittedRayT();
        uint k=3*q.CommittedPrimitiveIndex();
        Vertex a=Mesh[k],b=Mesh[k+1],c=Mesh[k+2];
        float2 f=q.CommittedTriangleBarycentrics();
        float3 w=float3(1-f.x-f.y,f);
        float3 p=Eye+depth*d;
        uint m=a.material;
        float3 base=Decode(a.tint)*w.x+Decode(b.tint)*w.y+Decode(c.tint)*w.z;
        float3 normal=w.x*a.n+w.y*b.n+w.z*c.n;
        float3 n=normal*rsqrt(max(dot(normal,normal),1e-8));
        if(dot(n,d)>0)n=-n;
        float rough=Noise(p*5.3)+.45*Noise(p*24)+.21*Noise(p*86)-.83;
        if(m<=2 || m==7 || m==8){
            float veins=sin(p.y*18+3*Noise(p*.7)+rough);
            base*=max(.19,1+rough*.93+.13*veins);
            if(m==0)base*=.88+.2*sin(p.x*6+p.z*3+4*Noise(.48*p));
            n=normalize(n+.22*float3(rough,Noise(p*10)-.5,Noise(p*12)-.5));
        }
        if(m==10 || m==11 || m==18){
            base*=.85+.5*rough+.31*smoothstep(.48,.68,Noise(p*2.5));
        }
        if(m==10 || m==11 || m==12 || m==16){
            // Stable microrelief in triangle coordinates follows the flexing skin.
            float2 st=f*float2(length(b.p-a.p),length(c.p-a.p))*19;
            float3 seed=float3(st,k%191);
            float pores=Noise(seed)+.39*Noise(seed*2.63)-.695;
            float ridges=smoothstep(.37,.49,abs(frac(st.x+.15*sin(st.y*4))-.5));
            base*=max(.32,.76+.54*pores+.12*ridges);
            n=normalize(n+.14*pores*normalize(b.p-a.p));
            if(m==16)base*=.52+.38*Noise(seed*3);
        }
        float sunlit=exp(.059*min(0,p.y));
        float4 wave=Wave(p.xz-L.xz*p.y/L.y);
        float focus=(Flags&8)?1:.64+wave.x*4.3+wave.y*.87;
        float3 key=normalize(Eye+Right*1.4+Up*.42-p);
        float solar=deep<.95?Visible(p+.014*n,L,72):1;
        solar=lerp(solar,1,smoothstep(.8,.95,deep));
        float lantern=deep>.03?Visible(p+.014*n,key,max(.03,depth-.1)):1;
        lantern=lerp(1,lantern,smoothstep(.03,.25,deep));
        float wrap=(m>=3&&m<=6)||m==11||m==22?.52:.12;
        float3 daylight=float3(.85,1.22,1.39)*sunlit*(.34+.29*n.y+focus*2.2*solar*saturate(dot(n,L)+wrap));
        float3 artificial=float3(.87,1.12,1.24)*beam*(2+deep*6)/(1+.009*depth*depth);
        radiance=base*(daylight+artificial*(.11+lantern*saturate(dot(n,key)+wrap))+deep*float3(.035,.15,.26));
        float rim=pow(saturate(1+dot(n,d)),3);
        if(m>=10 && m<=19){
            float glint=pow(saturate(dot(reflect(d,n),key)),m==17?190:44);
            radiance+=artificial*(glint*(m==17?1.7:.12)+rim*.09)+rim*float3(.02,.23,.36);
            if(m==18)radiance+=sunlit*float3(.56,.87,1)*pow(saturate(dot(reflect(d,n),L)),18)*5;
        }
        if(m==15||m==16||m==19||m==21||m==22)
            radiance+=base*(m==15?6:m==16?.69:m==19?.78:3)*(.82+.18*sin(Time*3+p.z*1.2+p.x*.69));
        if(m==20)radiance+=base*(1.35+1.38*Noise(p*4+Time));
        if(m==30){
            float glow=saturate(4.2*min(w.x,min(w.y,w.z)));
            radiance=lerp(sea,base*(a.tint==0x32ffef?3:.3*beam),glow*smoothstep(.8,3,depth));
        }
        if(!(Flags&4) && p.z>47)[unroll]for(int j=0;j<3;j++){
            float3 v=Outlet(j)-p;
            radiance+=float3(1,.18,.024)*(.09+base)*9/(1+dot(v,v));
        }
    }else if(surface<105){
        float4 sky=Wave(Eye.xz+surface*d.xz);
        radiance=float3(.09,.68,.94)*(.8+sky.w+sky.x*2+sky.z)+float3(4,5,4)*pow(saturate(dot(d,L)),28);
    }
    float3 trans=exp(-depth*extinction);
    float3 total=lerp(sea,radiance,trans);
    float jtr=frac(dot(jitter,float2(11.3,13.7)));
    if(deep<.98 && !(Flags&8)){
        float stepM=min(54,depth)/12;
        float shafts=0;
        [loop]for(int h=0;h<12;h++){
            float s=(h+jtr)*stepM;
            float3 p=Eye+s*d;
            float4 a=Wave(p.xz-L.xz*p.y/L.y);
            shafts+=(a.y+.54*a.w)*exp(-.07*s+.039*p.y)*stepM;
        }
        total+=float3(.026,.087,.091)*shafts*(.36+2*pow(saturate(dot(d,L)),4));
    }
    total+=float3(.011,.032,.043)*deep*beam*(1-exp(-depth*.12));
    // Extinction and in-scattering from each turbulent black smoker.
    if(!(Flags&4)&&Eye.z>29&&Eye.z<91){
        [loop]for(int i=0;i<3;i++){
            float3 src=Outlet(i);
            float mid=dot(src+float3(1,6,0)-Eye,d);
            float start=max(0,mid-14),span=min(depth,mid+15)-start;
            if(span<=0 || length(Eye+mid*d-src-float3(1,6,0))>15)continue;
            float opacity=0;
            [loop]for(int h=0;h<22;h++){
                float3 p=Eye+d*(start+(h+jtr)*span/22)-src;
                float y=p.y;
                p.x-=y*.14+.33*sin(y*1.6-Time*2+i);
                p.z+=.22*sin(y*2-Time*1.7);
                float radius=.49+y*.235;
                float rho=saturate(1-length(p.xz)/max(.1,radius))*smoothstep(-.5,.6,y)*(1-smoothstep(9,16,y));
                if(rho>0){
                    float3 u=p*1.6-float3(0,Time*2.7,0);
                    opacity+=rho*saturate(1.7*Noise(u)+.73*Noise(u*2.3)-.43)*span*.068;
                }
            }
            // Reapply the water column in front of each plume. Distant
            // smoke cannot erase the lit ocean between its source and us.
            float3 front=exp(-extinction*max(0,mid-3));
            float3 smoke=lerp(sea,float3(.003,.008,.014)+.013*beam,front);
            total=lerp(total,smoke,(1-exp(-opacity))*smoothstep(29,42,Eye.z)*(1-smoothstep(84,91,Eye.z)));
            float along=clamp(dot(src-Eye,d),0,depth);
            total+=float3(1,.16,.025)*exp(-1.65*length(Eye+d*along-src)-along*.083)*1.28;
        }
    }
    return total;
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
        float3 col=Water(d,float2(cos(f),sin(f)),depth);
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

// Crack lengths advance from off-axis stress concentrators. Preserve each
// fracture in glass space as the housing rolls and the ocean rushes in.
float Fracture(float2 p,float age,float phase)
{
    if(age<=0)return 0;
    float r=length(p), a=atan2(p.y,p.x)+phase;
    if(r>age*1.65)return 0;
    float wobble=.087*sin(19*r+phase)+.023*sin(123*r);
    float cut=abs(frac((a+wobble)*1.4323945)-.5);
    float d=cut*r*.69;
    float2 cell=float2(floor((a+wobble)*1.4323945),floor(r*7));
    float flank=abs(frac(r*7+.17*sin(19*a)+.6*Hash(float3(cell,phase)))-.5);
    float across=flank*.14+.025*max(0,cut-.24);
    d=min(d,across+.003*step(.35,Hash(float3(cell,phase))));
    return (exp(-1200*d)+.23*exp(-230*d))*saturate((1.65*age-r)*58);
}
float4 PresentPS(Screen s):SV_Target
{
    float2 uv=s.uv;
    float2 xy=(uv-.5)*float2(Aspect,1);
    float crack=0, surge=0, froth=0, shard=0;
    float age=Time-45.6;
    if(Time>42.3 && !(Flags&16)){
        float2 u=xy;
        if(age>0){
            float2 tile=u*float2(8,7);
            float first=8,second=8;
            float2 slice=0;
            [unroll]for(int i=-1;i<=1;i++)[unroll]for(int j=-1;j<=1;j++){
                float2 q=floor(tile)+float2(i,j);
                float2 v=float2(Hash(float3(q,1)),Hash(float3(q,7)))-.5;
                float2 dist=q+.5+.87*v-tile;
                float ds=dot(dist,dist);
                second=min(second,max(ds,first));
                if(ds<first){slice=v;first=ds;}
            }
            shard=exp(-56*(sqrt(second)-sqrt(first)))*saturate(age*10);
            u+=slice*min(.34,age*.4);
            uv+=slice*min(.26,age*.4);
            float3 jet=float3(7*xy+float2(1,-3)*age,age*3);
            float flow=Noise(jet)+.57*Noise(jet*2.4)+.31*Noise(jet*5.8)+.18*Noise(jet*13);
            surge=smoothstep(.25,1.1,age+(flow-1)*.73+length(xy)*.34);
            uv+=surge*.091*float2(flow-1,Noise(2*jet)-.5);
            float cells=0;
            [unroll]for(int layer=0;layer<3;layer++){
                float2 grid=xy*(13+layer*16)+float2(1.8*sin(4*xy.y+age),age*(8+layer*4));
                float g=Hash(float3(floor(grid),layer));
                float2 local=frac(grid)-.5+.13*sin(33*g+float2(0,1.57));
                float ring=length(local)-.055-.22*g;
                cells+=exp(-abs(ring)*95)*saturate(g-.4)*(.54-1.8*local.y);
            }
            froth=(pow(saturate(flow*.58),5)+.49*cells)*surge;
        }
        crack=Fracture(u+float2(.58,.12),Time-42.3,1)+Fracture(u-float2(.49,.32),Time-44.1,4);
        uv+=crack*.009*float2(-1,1);
    }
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
    if(Time>42.3 && !(Flags&16)){
        col+=float3(.38,.83,.99)*(crack*.81+shard*1.33);
        col=lerp(col,float3(.012,.056,.092)+float3(.72,1.7,2.15)*froth,surge);
        if(age>0)col+=float3(.44,.8,1)*exp(-age*12);
        col*=1-.986*smoothstep(.94,2.34,age);
    }
    float2 e=s.uv-.5;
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
