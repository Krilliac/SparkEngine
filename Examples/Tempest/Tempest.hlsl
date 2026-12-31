// Tempest — all positions in metres relative to the moving ship.
cbuffer Scene : register(b0) { float4 shot; }
float4 VS(uint id:SV_VertexID):SV_Position {
    return float4(float2((id<<1)&2,id&2)*2-1,0,1);
}
float rndT(float2 p) {
    float3 a=frac(p.xyx*float3(.1031,.103,.0973));
    a+=dot(a,a.yzx+33.33);
    return frac((a.x+a.y)*a.z);
}
float mistT(float2 p) {
    float2 i=floor(p),f=frac(p);
    f=f*f*(3-2*f);
    return lerp(lerp(rndT(i),rndT(i+float2(1,0)),f.x),
                lerp(rndT(i+float2(0,1)),rndT(i+1),f.x),f.y);
}
float3 Sky(float3 rd,float t,float flash) {
    float2 p=rd.xz/(.16+max(rd.y,0))*1.5+float2(t*.043,t*.012);
    float cloud=0, a=.52;
    [unroll] for(int i=0;i<6;i++) {
        cloud+=a*mistT(p);
        p=mul(float2x2(1.75,-1.1,1.1,1.75),p)+17.3;
        a*=.51;
    }
    float light=saturate(dot(rd,normalize(float3(-.4,.6,.55))));
    float3 haze=float3(.105,.175,.235);
    float3 sky=float3(.026,.056,.102)+float3(.27,.38,.48)*pow(light,7);
    sky*=.18+1.5*smoothstep(.29,.76,cloud);
    sky+=float3(.55,.74,1)*flash*(.2+cloud*cloud*3);
    if(flash>.016 && rd.y>0) {
        float2 axis=t<15 ? float2(-.34,-.94) :
                    t<30 ? float2(-.99,-.14) : normalize(float2(-.48,.89));
        float h=rd.y, x=dot(rd.xz,float2(axis.y,-axis.x));
        float ripple=(mistT(float2(h*31,41))-.5)*.074+
                     (mistT(float2(h*99,7))-.5)*.032+
                     (mistT(float2(h*450,21))-.5)*.012;
        float wire=abs(x-ripple+.18*h);
        float fork=abs(x+ripple*.5-.35*(.16-h));
        float core=exp(-wire*820)+.32*exp(-fork*1200)*smoothstep(0,.09,h)*(1-smoothstep(.12,.17,h));
        float fade=smoothstep(.65,.98,dot(rd.xz,axis))*(1-smoothstep(.18,.32,h));
        sky+=float3(.52,.73,1)*flash*fade*(core*14+1.5*exp(-wire*50));
    }
    return lerp(haze*(1+flash*3),sky,smoothstep(-.05,.24,rd.y));
}
#include "Ocean.hlsli"
#include "Ship.hlsli"

float2 turnT(float2 p,float a) {
    float s,c; sincos(a,s,c);
    return float2(c*p.x-s*p.y,c*p.y+s*p.x);
}
float boltT(float t) {
    return exp(-abs(t)*11)+.6*exp(-abs(t-.25)*20);
}
float3 sampleStorm(float2 pos,float t) {
    float flash=saturate(boltT(t-7.4)+boltT(t-20.3)*.7+boltT(t-36.6)+boltT(t-42.1)*.5);
    float2 uv=(pos.xy-.5*shot.yz)*float2(1,-1)/shot.z;
    float3 eye,aim;
    float lens=1.08;
    if(t<12) {
        eye=float3(48+5*t,9+.65*t,206-9*t);
        aim=float3(0,8,31-2*t);
    } else if(t<26) {
        eye=float3(53,20+5*sin(t*.4),90-(t-12)*10);
        aim=float3(0,12,eye.z-26);
        lens=.87;
    } else if(t<34.5) {
        eye=float3(43+1.2*(t-26),28,32-(t-26)*3.7);
        aim=float3(14,13-11*smoothstep(27.8,30,t),10);
        lens=1.28;
    } else {
        float u=t-34.5;
        eye=float3(125+3*u,42+1.8*u,-158+11*u);
        aim=float3(0,11,30-3*u);
        lens=.91;
    }
    eye.y=max(eye.y,SeaHeight(eye.xz,t)+2.5)+.45*sin(1.8*t);
    float3 fw=normalize(aim-eye);
    float3 side=normalize(cross(float3(0,1,0),fw));
    uv=turnT(uv,.024*sin(.93*t));
    float3 rd=normalize(fw*lens+side*uv.x+cross(fw,side)*uv.y);
    // Sample separated stations, with a small response lag and limited angular travel.
    float lag=max(0,t-.36);
    float bow=SeaHeight(float2(0,55),lag), stern=SeaHeight(float2(0,-55),lag);
    float port=SeaHeight(float2(-12,0),lag), star=SeaHeight(float2(12,0),lag);
    float3 ro=eye, dir=rd;
    ro.y-=(bow+stern+port+star)*.23;
    float pitch=clamp((bow-stern)/114,-.21,.21);
    float roll=clamp((port-star)/34,-.23,.23);
    ro.yz=turnT(ro.yz,pitch); dir.yz=turnT(dir.yz,pitch);
    ro.xy=turnT(ro.xy,roll); dir.xy=turnT(dir.xy,roll);
    float3 hull,water;
    float age=t-29.68;
    float2 impactXZ=float2(21.72+2.1*(1-exp(-max(age,0))),10);
    float3 impact=float3(impactXZ.x,0,impactXZ.y);
    if(t>=29.5 && t<34.5) impact.y=SeaHeight(impactXZ,t);
    float3 local=impact;
    local.y-=(bow+stern+port+star)*.23;
    local.yz=turnT(local.yz,pitch);
    local.xy=turnT(local.xy,roll);
    float d=ShipHit(ro,dir,t,flash,local,hull);
    float w=SeaHit(eye,rd,t,flash,d,water);
    float depth=min(d,w);
    float3 col=w<d?water:hull;
    float3 sky=Sky(rd,t,flash);
    col=depth>9999?sky:lerp(col,sky,1-exp(-depth*.00165));
    // Ballistic spray fan around the loose container's water entry.

    if(age>0 && age<2.6) {
        float3 center=impact;
        float along=dot(center-eye,rd);
        float density=0;
        [loop] for(int j=0;j<24;j++) {
            float ray=along-14+j*1.15;
            if(ray>=depth) break;
            float3 rel=eye+ray*rd-center;
            float2 off=rel.xz;
            off.y-=clamp(off.y,-4.7,4.7);
            float r=length(off);
            float crest=age*(10.8-4.9*age);
            float h=rel.y/max(.1,crest);
            float2 field=float2(atan2(off.y,off.x)*6,rel.y-age*4);
            float breakup=mistT(field)+.45*mistT(field*3.7);
            float ring=abs(r-1.35-age*(2.6+2*h));
            density+=saturate(1.4-ring*.67)*smoothstep(0,.23,rel.y)
                     *saturate(2.4*(breakup+.18-h))*saturate(crest);
        }
        col=lerp(col,float3(.52,.68,.76),1-exp(-density*.64));
    }
    // Wind shears three depths of rain across the lens.
    [unroll] for(int k=0;k<3;k++) {
        float2 q=float2(uv.x-.31*uv.y,uv.y)*float2(270,13)/(1+.7*k);
        q+=float2(2*k,17+3*k)*t;
        float n=rndT(floor(q));
        float2 f=frac(q)-.5;
        float streak=saturate(1-abs(f.x)*4)*saturate(1-abs(f.y)*2)*smoothstep(.85,1,n);
        col+=float3(.09,.13,.17)*streak*(.5+flash);
    }
    col*=lerp(.66,1.05,saturate(flash))*saturate(1-.32*dot(uv,uv));
    col=max(0,col);
    col=saturate((col*(2.51*col+.03))/(col*(2.43*col+.59)+.14));
    col*=smoothstep(0,.6,t)*(1-smoothstep(49,50,t));
    return col;
}
// Spatial supersampling with a half-frame shutter for the 60 Hz master.
float4 PS(float4 pos:SV_Position):SV_Target {
    uint count=(uint)clamp(shot.w,1,4);
    float3 sum=0;
    [loop] for(uint i=0;i<count;i++) {
        float phase=(i+.5)/count;
        float2 offset=float2(phase-.5,((i*(count==3?2:3)+(count==3?1:0))%count+.5)/count-.5);
        sum+=sampleStorm(pos.xy+offset,clamp(shot.x+phase/120,0,50));
    }
    return float4(pow(sum/count,1/2.2),1);
}
