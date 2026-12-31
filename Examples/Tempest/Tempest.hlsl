// Tempest - all positions in metres relative to the moving ship.
cbuffer Scene : register(b0) {
    float4 shot;
    float4 hullPose;       // heave, inverse pitch/roll, depth on deck
    float4 cargoPose;      // world centre and angle
    float4 waterContact;   // time, horizontal position, entry speed
    float4 stormEvents;    // break time, damage, bow wash, stern wash
    float4 stormControls;  // sea state, wind, buoyancy, free camera
    float4 cameraPosition;
    float4 cameraAngles;
}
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
#include "Weather.hlsli"
#include "Ocean.hlsli"
#include "Ship.hlsli"

float2 turnT(float2 p,float a) {
    float s,c; sincos(a,s,c);
    return float2(c*p.x-s*p.y,c*p.y+s*p.x);
}
float boltT(float t) {
    return exp(-abs(t)*11)+.6*exp(-abs(t-.25)*20);
}
float3 shipWorld(float3 p) {
    p.xy=turnT(p.xy,-hullPose.z);
    p.yz=turnT(p.yz,-hullPose.y);
    p.y+=hullPose.x;
    return p;
}
float3 sampleStorm(float2 pos,float t) {
    float flash=saturate(boltT(t-7.4)+boltT(t-20.3)*.7+boltT(t-36.6)+boltT(t-42.1)*.5);
    float2 uv=(pos.xy-.5*shot.yz)*float2(1,-1)/shot.z;
    float3 eye,aim;
    float lens=1.08;
    bool freeView=stormControls.w>.5;
    bool bridge=!freeView && t>=18 && t<26;
    float3 glass=0;
    float2 pane=uv;
    if(freeView) {
        eye=cameraPosition.xyz;
        float yaw=cameraPosition.w, pitch=cameraAngles.x;
        aim=eye+float3(sin(yaw)*cos(pitch),sin(pitch),cos(yaw)*cos(pitch));
    } else if(bridge) {
        eye=shipWorld(float3(4+.7*sin(t*.6),21.45,-47.8));
        aim=shipWorld(float3(12-2*(t-18),14,35));
        lens=.76;
        uv+=GlassOffset(uv,t,glass);
    } else if(t<12) {
        eye=float3(48+5*t,9+.65*t,206-9*t);
        aim=float3(0,8,31-2*t);
    } else if(t<26) {
        eye=float3(53,20+5*sin(t*.4),90-(t-12)*10);
        aim=float3(0,12,eye.z-26);
        lens=.87;
    } else if(t<34.5) {
        eye=float3(43+1.2*(t-26),28,32-(t-26)*3.7);
        aim=lerp(float3(14,13,10),float3(clamp(cargoPose.x,14,27),max(2,cargoPose.y),10),.65);
        lens=1.28;
    } else if(t>=43.45 && t<47) {
        // Track the starboard passage as the last of the wall drains over the rail.
        eye=shipWorld(float3(14.85,12.85,-49+4.8*(t-43.45)));
        aim=shipWorld(float3(13.0,7.4,-32+5*(t-43.45)));
        lens=.81;
    } else {
        float u=t-34.5;
        eye=float3(125+3*u,42+1.8*u,-158+11*u);
        aim=float3(0,11,30-3*u);
        lens=.91;
    }
    if(!freeView && !bridge) eye.y=max(eye.y,SeaHeight(eye.xz,t)+2.5)+.45*sin(1.8*t);
    float3 fw=normalize(aim-eye);
    bool mounted=bridge || (!freeView && t>=43.45 && t<47);
    float3 up=mounted ? shipWorld(float3(0,1,0))-float3(0,hullPose.x,0) : float3(0,1,0);
    float3 side=normalize(cross(up,fw));
    if(!mounted && !freeView) uv=turnT(uv,.024*sin(.93*t));
    float3 rd=normalize(fw*lens+side*uv.x+cross(fw,side)*uv.y);
    float3 ro=eye,dir=rd;
    ro.y-=hullPose.x;
    ro.yz=turnT(ro.yz,hullPose.y); dir.yz=turnT(dir.yz,hullPose.y);
    ro.xy=turnT(ro.xy,hullPose.z); dir.xy=turnT(dir.xy,hullPose.z);
    float3 hull,water;
    float d=ShipHit(ro,dir,t,flash,eye,rd,hull);
    float age=waterContact.x<0 ? -1 : t-waterContact.x;
    float3 impact=float3(waterContact.y,0,waterContact.z);
    if(age>=0 && age<2.6) impact.y=SeaHeight(impact.xz,t);
    float w=SeaHit(eye,rd,t,flash,d,water);
    float depth=min(d,w);
    float3 col=w<d?water:hull;
    float3 sky=depth>9999 ? Sky(rd,t,flash) : float3(.105,.175,.235)*(1+flash*3);
    col=depth>9999?sky:lerp(col,sky,1-exp(-depth*.00165));
    // Ballistic spray fan around the loose container's water entry.

    if(age>0 && age<2.6) {
        float3 center=impact;
        float along=dot(center-eye,rd);
        float density=0;
        [loop] for(int j=0;j<24;j++) {
            float ray=max(0,along-14)+j*1.15;
            if(ray>=depth) break;
            float3 rel=eye+ray*rd-center;
            float2 off=rel.xz;
            off.y-=clamp(off.y,-4.7,4.7);
            float r=length(off);
            float crest=age*(clamp(.78*waterContact.w,4,13)-4.9*age);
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
        float2 q=float2(uv.x-.31*stormControls.y*uv.y,uv.y)*float2(270,13)/(1+.7*k);
        q+=float2(2*k,17+3*k)*t;
        float n=rndT(floor(q));
        float2 f=frac(q)-.5;
        float streak=saturate(1-abs(f.x)*4)*saturate(1-abs(f.y)*2)*smoothstep(.85,1,n);
        col+=float3(.09,.13,.17)*streak*(.5+flash)*stormControls.y;
    }
    if(bridge) {
        // Mullions, laminated glass and the instrument binnacle stay fixed
        // relative to the camera. The vessel carries the camera through waves.
        float edge=min(abs(abs(pane.x)-.58),abs(pane.y+.405));
        float seal=smoothstep(.014,.019,edge);
        float3 frame=float3(.009,.015,.021)+.035*exp(-abs(edge-.012)*800);
        col=lerp(frame,col*float3(.83,.96,1)+glass,seal);
        if(pane.y<-.405) {
            float2 panel=pane*float2(16,12);
            float2 dial=float2(frac(pane.x*3.2)-.5,(pane.y+.475)*3.2);
            float radius=length(dial);
            float angle=atan2(dial.y,dial.x);
            float ring=1-smoothstep(0,.006,abs(radius-.192));
            float marks=step(.14,radius)*step(radius,.18)*step(.76,cos(angle*36));
            float gaugeIndex=floor(pane.x*3.2);
            float reading=gaugeIndex<0 ? 1.6+4*hullPose.z+.6*gaugeIndex :
                          .7+.45*gaugeIndex+3*hullPose.y+.16*sin(t+gaugeIndex);
            float needle=step(radius,.155)*smoothstep(.994,1.,cos(angle-reading));
            float3 gauge=float3(.065,.255,.235)*(ring+marks)+float3(.82,.29,.07)*needle;
            float led=1-smoothstep(.032,.078,length(frac(panel)-.5));
            col=frame*.44+gauge+float3(.08,.68,.49)*led*step(.23,radius)*step(.45,rndT(floor(panel)));
        }
    }
    col*=lerp(.66,1.05,saturate(flash))*saturate(1-.32*dot(uv,uv));
    col=max(0,col);
    col=saturate((col*(2.51*col+.03))/(col*(2.43*col+.59)+.14));
    col*=smoothstep(0,.6,t)*(1-smoothstep(49,50,t));
    return col;
}
// All spatial samples share a single physics instant, including at camera cuts.
float4 PS(float4 pos:SV_Position):SV_Target {
    uint count=(uint)clamp(shot.w,1,4);
    float3 sum=0;
    [loop] for(uint i=0;i<count;i++) {
        float phase=(i+.5)/count;
        float2 offset=float2(phase-.5,((i*(count==3?2:3)+(count==3?1:0))%count+.5)/count-.5);
        sum+=sampleStorm(pos.xy+offset,shot.x);
    }
    return float4(pow(sum/count,1/2.2),1);
}
