// Cinderfall | SparkEngine D3D12. All geometry, materials and effects are evaluated in world space.
cbuffer Shot : register(b0) { float4 shot; }
float4 VS(uint id : SV_VertexID) : SV_Position
{
    return float4(float2((id << 1) & 2, id & 2) * 2 - 1, 0, 1);
}
static const float TAU = 6.28318530718;
float2 rot(float2 p, float a)
{
    float s, c;
    sincos(a, s, c);
    return float2(c*p.x-s*p.y,s*p.x+c*p.y);
}
float cfHash(float3 p)
{
    p=frac(p*float3(.1031,.11369,.13787));
    p+=dot(p,p.yzx+19.19);
    return frac((p.x+p.y)*p.z);
}
float noise3(float3 p)
{
    float3 b=floor(p), a=frac(p);
    a=a*a*(3-2*a);
    float4 h=frac((dot(b,float3(1,57,113))+float4(0,57,113,170))*.1031);
    float4 j=frac(h+.1031);
    h*=h+33.33; j*=j+33.33;
    float4 f=lerp(frac((h+h)*h),frac((j+j)*j),a.x);
    return lerp(lerp(f.x,f.y,a.y),lerp(f.z,f.w,a.y),a.z);
}
float fbm(float3 p)
{
    float s=0;
    [unroll] for(int i=0;i<5;++i) {
        s+=exp2(-1.-i)*noise3(p);
        p=p.yzx*2.071+float3(5.1,1.3,7.9);
    }
    return s;
}
#include "Relic.hlsli"
#include "Basalt.hlsli"

float2 nearer(float2 a,float2 b) { return a.x<b.x?a:b; }
static const float3 originRelic=float3(0,5,0);

// Nave of clustered shafts with pointed archivolts and gilded spring lines.
float2 nave(float3 p)
{
    float3 q=float3(abs(p.x)-6.8,p.y,p.z);
    float bay=floor((q.z+3.5)/7);
    q.z-=bay*7;
    float2 local=float2(q.x,abs(q.z)-3.5);
    float radius=length(local);
    float turn=atan2(local.y,local.x+.00001);
    float foot=saturate(1.0-q.y/2.7);
    float h=7.4;
    float flute=.048*cos(turn*12)+.018*cos(turn*24);
    float capital=max(0,1-abs(q.y-h)*1.4);
    float shaft=radius-(.56+foot*.73+flute+.39*capital);
    float collar=abs(abs(q.y-h)-.43)-.072;
    float band=max(min(collar,abs(q.y-1.8)-.09),radius-.98);
    float2 r=nearer(float2(shaft,1),float2(band,2));
    float arc=length(float2(abs(q.z)+1.15,max(q.y-h,0)))-4.65;
    float2 arch=float2(q.x,arc);
    float rib=min(length(arch)-.38,length(float2(abs(q.x)-.39,arc-.21))-.19);
    r=nearer(r,float2(max(rib,h-q.y),1));
    r=nearer(r,float2(max(length(float2(abs(q.x)-.48,arc-.025))-.053,h-q.y),2));
    // Flying buttresses sweep outwards toward the ice cliffs.
    float support=length(float2(q.x-6.5,q.y-4.8))-6.55;
    r=nearer(r,float2(max(length(float2(support,local.y))-.33,-q.x),1));
    float finial=radius-.69+.16*max(q.y-11,0);
    r.x=max(r.x,min(q.y-12.35,finial));
    r.x=max(r.x,abs(p.z)-17.9);
    return r;
}
float2 scene(float3 p,float t)
{
    float3 l=p-originRelic;
    float bound=length(l)-3.65;
    float2 d=float2(bound,10);
    [branch] if(bound<.4) d=relicMap(l,t);
    return nearer(d,nave(p));
}
float3 cfNormal(float3 p,float t,float e)
{
    float2 k=float2(1,-1)*e;
    return normalize(k.xyy*scene(p+k.xyy,t).x+k.yyx*scene(p+k.yyx,t).x+
                     k.yxy*scene(p+k.yxy,t).x+k.xxx*scene(p+k.xxx,t).x);
}
// Disk-light penumbra estimate from the closest occluder along a light ray.
float cfShadow(float3 p,float3 n,float3 ray,float t,float endRay)
{
    float visibility=1,dist=.022;
    [loop] for(int i=0;i<22;i++){
        if(dist>endRay)break;
        float h=scene(p+n*.019+ray*dist,t).x;
        visibility=min(visibility,7.5*h/dist);
        if(visibility<.018)break;
        dist+=clamp(.88*h,.016,1.35);
    }
    return saturate(visibility);
}
float3 cathedral(float3 p,float3 n,float3 v,float id,float t)
{
    float3 w=p*3;
    float a=fbm(w);
    float stone=fbm(w*3.4+3*a);
    float3 pert=float3(noise3(w*27),noise3(w.zxy*25),noise3(w.yzx*29))-.5;
    n=normalize(n+.31*pert);
    float3 l=originRelic-p;
    float3 sun=normalize(float3(-.65,.47,.6));
    float3 base=lerp(float3(.027,.023,.031),float3(.23,.21,.19),stone*stone+a*.23);
    float seam=smoothstep(.44,.493,abs(frac(p.y*.94+.035*stone)-.5));
    base*=1-.69*seam;
    if(id>1.5) base=float3(.79,.35,.063)*(.55+stone);
    float3 glow=float3(1,.21,.035)*(.76+2.8*saturate(-n.y))*exp(-.34*p.y);
    glow+=float3(1,.33,.08)*61*saturate(dot(n,normalize(l)))/dot(l,l);
    float3 sky=float3(.25,.49,.92)*(.115+1.55*saturate(dot(n,sun)));
    sky*=.27+.73*cfShadow(p,n,sun,t,18.);
    float spec=pow(saturate(dot(reflect(-v,n),sun)),30);
    float ao=saturate(scene(p+.47*n,t).x/.47);
    float d=length(p.xz);
    float lineGlow=exp(-abs(p.y-1.66)*90)+exp(-abs(p.y-7.92)*120);
    float veins=pow(1-saturate(23*abs(a-.53)),3)*smoothstep(.34,.85,stone);
    float3 gold=float3(1,.21,.035)*(lineGlow*2+veins*(.7+sin(d+t*TAU/6)*.45));
    return gold+(.25+.75*ao)*(base*(glow+sky)+spec*sky*.27);
}
float3 skyColor(float3 d,float3 ro,float t)
{
    float mu=saturate(dot(normalize(float3(-.52,.42,.76)),d));
    float3 pos=d*3.3+float3(rot(float2(.22,0),t*TAU/24),0);
    float cloud=fbm(pos*float3(1,2.9,1)+fbm(pos*1.9));
    float3 sky=lerp(float3(.51,.74,.96),float3(.018,.045,.11),saturate(d.y*1.6));
    sky*=.25+1.4*smoothstep(.24,.8,cloud);
    sky+=float3(.57,.78,1)*(pow(mu,9)*2+12*pow(mu,370))*(.15+cloud);
    [loop] for(int k=0;k<3;k++){
        float3 b=(ro+d*(90-25*k))*.075+17*k;
        float ridge=fbm(float3(b.x,1,b.z));
        float crag=1-abs(2*fbm(b*3)-1);
        float y=.13-.076*k+.71*ridge*ridge+.12*crag;
        float snow=smoothstep(.1,.36,d.y+crag*.2-ridge*.14);
        float3 peak=lerp(float3(.013,.025,.049),float3(.23,.39,.55),snow*crag*crag);
        peak+=float3(.052,.105,.16)*(2-k);
        sky=lerp(sky,peak,smoothstep(-.003,.003,y-d.y));
    }
    float storm=fbm(7*d+float3(0,0,sin(t*TAU/24)));
    sky*=.33+storm;
    return sky*float3(.065,.105,.165);
}

// World-space ember field. Streaks elongate with rise speed.
float3 cinders(float3 ro,float3 rd,float hit,float t)
{
    float3 sum=0;
    [loop] for(int j=1;j<=24;j++){
        float d=j*.79;
        if(d>hit)break;
        float3 p=ro+rd*d;
        float2 cell=p.xy*1.27;
        cell.x+=.23*sin(p.y*1.3+t*TAU/3+j)+.31*sin(t*TAU/6+j);
        cell.y-=t*(1+(j&3)*.5);
        float3 key=float3(floor(cell),j);
        key.y-=floor(key.y/(24+12*(j&3)))*(24+12*(j&3));
        float rnd=cfHash(key);
        float2 del=frac(cell)-.15-.7*float2(rnd,cfHash(key.zxy+.88));
        del.y*=.38+.33*rnd;
        float b=dot(del,del);
        float intensity=saturate(1-p.y*.085)*smoothstep(.84,.99,rnd);
        sum+=intensity*(7*exp(-b*13200)+.31*exp(-b*660))*float3(1,.16+.5*rnd*rnd,.035);
    }
    return sum;
}
// Turbulent incandescent shell behind a faster shock front.
float3 ignition(float3 ro,float3 rd,float depth,float t)
{
    float clock=t-15.78;
    float power=smoothstep(-2.4,.05,clock)*(1-smoothstep(.38,3.9,clock));
    float3 local=ro-originRelic;
    float along=-dot(local,rd);
    float3 nearest=local+rd*along;
    float radius=length(nearest);
    float epoch=max(0,clock);
    float3 result=0;
    if(power>.0001 && along>0){
        float wave=1.63+epoch*6.7;
        float hot=1.97+epoch*2.23;
        float contact=along-sqrt(max(0,wave*wave-radius*radius));
        if(contact>0 && contact<depth && radius<wave+.28){
            float frost=fbm((local+rd*contact)*3.3+t*.21);
            float flash=exp(-epoch*1.94)*smoothstep(-.035,.042,clock);
            result+=float3(1,.46,.14)*flash*(.05+5.7*exp(-abs(radius-wave)*14))*(.5+frost);
        }
        float start=max(0,along-hot-1.15);
        float stepSize=max(0,min(depth,along+hot+1.15)-start)/28;
        if(stepSize>0 && radius<hot+1.18){
            [loop] for(int k=0;k<28;k++){
                float3 p=local+rd*(start+stepSize*(k+.5));
                float len=length(p);
                float3 q=p*(3.35/max(len,.001)+.32)-float3(0,t*1.6,0);
                float f=fbm(q+noise3(q*2));
                float density=exp(-abs(len-hot+(f-.47)*1.95)*7.8);
                float streak=saturate((f-.27)*2.9);
                result+=lerp(float3(.7,.034,.002),float3(5,.95,.06),streak*streak)*
                    (density*stepSize*power*exp(-epoch*.82));
            }
        }
        result+=float3(2.8,1.55,.48)*exp(-abs(clock-.19)*6.5)*
            (exp(-radius*.35)+exp(-abs(nearest.y)*12)*exp(-radius*.55));
    }
    return result;
}

float3 illuminate(float3 ro,float3 rd,float t)
{
    float plane=rd.y<-.0001?-ro.y/rd.y:120;
    float limit=min(plane,48.);
    float depth=.03,halo=0;
    float2 m=0;
    bool found=false;
    [loop] for(int i=0;i<156;i++){
        if(depth>=limit)break;
        float3 p=ro+depth*rd;
        m=scene(p,t);
        if(m.x<max(.0006,.00023*depth)){found=true;break;}
        float stepLen=max(.0005,m.x*.78);
        halo+=exp(-max(0,length(p-originRelic)-1.65)*2.2)*min(limit-depth,stepLen);
        depth+=stepLen;
    }
    float3 col=0;
    float heat=pow(saturate(.5+.5*cos((t-16)*TAU/24)),12);
    if(found){
        float3 p=ro+rd*depth;
        float3 n=cfNormal(p,t,max(.001,.00027*depth));
        if(m.y>=10){
            col=relicShade(p-originRelic,n,-rd,m.y,t);
            if(m.y>10)col*=.46+.54*cfShadow(p,n,normalize(float3(-.6,.83,-.4)),t,6.);
        }
        else col=cathedral(p,n,-rd,m.y,t);
    }else{
        depth=min(plane,65.);
        if(plane<65)col=groundShade(ro+depth*rd,-rd,t);
        else col=skyColor(rd,ro,t);
    }
    float3 rel=originRelic-ro;
    float radial=length(rel-rd*clamp(dot(rel,rd),0.,depth));
    float3 fire=float3(1,.19,.025);
    col+=fire*(.68+1.6*heat)*(.14*halo+.017*exp(-max(0,radial-2)*.77));
    float mist=0,ash=0;
    float3 blue=float3(.042,.11,.23);
    [loop] for(int j=0;j<14;j++){
        float len=min(depth,32.);
        float3 p=ro+rd*len*(j+.5)/14;
        float3 q=p*.52+float3(rot(float2(.48,0),t*TAU/12),0);
        float cloud=noise3(q)+.48*noise3(q*2.14);
        mist+=smoothstep(.51,1.25,cloud)*exp(-p.y*.73)*len*.008;
        float shaft=sin((p.x+1.31*p.y)*1.53+.34*p.z+1.4*noise3(q*.7));
        ash+=len*.0012*pow(saturate(shaft),5)*cloud;
    }
    col=lerp(col,blue*(.53+.38*saturate(rd.y+1)),(1-exp(-depth*.008))*.64);
    col+=blue*ash+fire*mist*(.22+.42*heat);
    return max(col,0)+ignition(ro,rd,depth,t)+cinders(ro,rd,depth,t);
}
float3 film(float2 uv,float t)
{
    float3 ro,aim;
    float lens;
    if(t<6){
        float u=t/6;
        ro=float3(-3.4+u*3.5,1.06+1.45*u,-16+7*u);
        aim=float3(0,2.55+2.1*u,0); lens=1.45;
    }else if(t<12){
        float u=(t-6)/6;
        ro=float3(0,3.38+u*3.7,0);
        ro.xz=rot(float2(0,-6.3),-.76+u*1.48);
        aim=float3(0,4.9,0); lens=1.85;
    }else if(t<17){
        float u=(t-12)/5;
        ro=float3(3.1-u*2.8,1.32+u*.64,-7.8-3.9*u);
        aim=float3(0,4.5,0); lens=1.24+u*.33;
    }else{
        float u=(t-17)/7;
        ro=float3(.3-u*3.7,1.96+4*sin(u*3.141593)-.90*u,-11.7-4.3*u);
        aim=float3(0,4.5-1.95*u,0); lens=1.57-.12*u;
    }
    float tremor=exp(-abs(t-16.08)*3.5)*.075;
    aim.xy+=tremor*float2(sin(75*t),sin(61*t+.7));
    float3 f=normalize(aim-ro), r=normalize(cross(float3(0,1,0),f));
    float3 rd=normalize(f*lens+r*uv.x+cross(f,r)*uv.y);
    return illuminate(ro,rd,t);
}
float4 PS(float4 pixel : SV_Position) : SV_Target
{
    float2 uv=(2*pixel.xy-shot.yz)/shot.z*float2(1,-1);
    float3 c=0;
    int samples=shot.w>=2 ? 4:1;
    [loop] for(int i=0;i<samples;i++){
        float2 jitter=samples==1?float2(0,0):rot(float2(.57,0),.46+i*1.5707963)/shot.z;
        c+=film(uv+jitter,shot.x);
    }
    c*=.68*(1-.48*smoothstep(.66,2.06,length(uv)))/samples;
    c=saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));
    return float4(pow(c,.454545)+(cfHash(float3(pixel.xy,1))-.5)/255.,1);
}
