// Tempest - all positions in metres relative to the moving ship.
cbuffer Scene : register(b0) {
    float4 shot;
    float4 hullPose;       // heave, inverse pitch/roll, depth on deck
    float4 cargoPose;      // world centre and angle
    float4 waterContact;   // time, horizontal position, entry speed
    float4 stormEvents;    // break time, damage, bow wash, stern wash
    float4 stormControls;  // sea state, wind, buoyancy, free camera
    float4 cameraPosition;
    float4 cameraAngles;   // camera pitch, cargo pitch, impact height, 3D water weight
    float4 earPosition;
    float4 earRight;       // listener right, section view enabled
    float4 earForward;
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
// The solid pass includes moving freight and the local deck film. Clip all
// three ocean intervals to its nearest depth, including the spray integral.
float3 oceanT(float3 eye, float3 rd, float t, float flash, float solid, float3 hull)
{
    float2 span = shipBounds(eye - float3(0, 12, 0), shipInverse(rd), float3(47, 31, 87));
    span = float2(max(0.0, span.x), min(solid, span.y));
    bool local = cameraAngles.w > 0.0 && span.y > span.x;
    float water = seaDistance(eye, rd, t, 0.0, local ? span.x : solid);
    seaPath path = seaEmpty();
    [branch]
    if (local && water > span.x)
    {
        path = seaMarch(eye, rd, t, flash, span);
        // Search after the grid for the backdrop. A height intersection
        // inside the box would fill cavities and hide the moving cargo.
        if (path.wetLength < 16.0 && span.y < solid)
            water = seaDistance(eye, rd, t, span.y, solid);
    }

    float3 haze = float3(0.105, 0.175, 0.235) * (1.0 + flash * 3.0);
    float3 color = 0;
    float depth = min(water, solid);
    float rearLength = max(0.0, path.wetLength - path.firstLength);
    [branch]
    if (path.wetLength < 16.0)
    {
        if (depth > 9999)
            color = Sky(rd, t, flash);
        else
        {
            color = hull;
            if (water < solid)
                color = seaShade(eye + rd * water, rd, t, flash, water, 0, 0, 0, float3(0, 0, 0));
            float air = path.front < depth ? max(0.0, depth - path.second - rearLength) : depth;
            color = lerp(color, haze, 1.0 - exp(-air * 0.00165));
        }
    }
    // Resolve a second entrance behind an overhang or airborne sheet.
    // Additional liquid along this ray contributes to the rear extinction.
    [branch]
    if (path.second < solid)
    {
        float3 p = eye + rd * path.second;
        color = seaShade(p, rd, t, flash, path.second, seaWeight(p), rearLength, 0.0, color);
    }
    [branch]
    if (path.front < solid)
    {
        float3 p = eye + rd * path.front;
        float nextDepth = min(depth, path.second);
        float airGap = max(0.0, nextDepth - path.front - path.firstLength);
        if (nextDepth < 9999 && path.firstLength < 16.0)
            color = lerp(color, haze, 1.0 - exp(-airGap * 0.00165));
        color = seaShade(p, rd, t, flash, path.front, seaWeight(p), path.firstLength, airGap, color);
        color = lerp(color, haze, 1.0 - exp(-path.front * 0.00165));
    }
    return path.sprayRadiance + color * path.sprayTransmission;
}

float3 sampleStorm(float2 pos,float t) {
    float flash=saturate(boltT(t-7.4)+boltT(t-20.3)*.7+boltT(t-36.6)+boltT(t-42.1)*.5);
    float2 uv=(pos.xy-.5*shot.yz)*float2(1,-1)/shot.z;
    float3 eye=earPosition.xyz;
    float3 fw=earForward.xyz;
    float3 side=earRight.xyz;
    bool freeView=stormControls.w>.5;
    bool bridge=!freeView && t>=18 && t<26;
    float3 glass=0;
    float2 pane=uv;
    float lens=1.08;
    if(bridge) {
        lens=.76;
        uv+=GlassOffset(uv,t,glass);
    } else if(!freeView) {
        if (t>=12 && t<18) lens=.87;
        if (t>=26 && t<31) lens=1.28;
        if (t>=31 && t<34.5) lens=1.03;
        if (t>=34.5) lens=t>=43.45 && t<47 ? .81 : .91;
    }
    float3 rd=normalize(fw*lens+side*uv.x+cross(fw,side)*uv.y);
    float3 ro=eye,dir=rd;
    ro.y-=hullPose.x;
    ro.yz=turnT(ro.yz,hullPose.y); dir.yz=turnT(dir.yz,hullPose.y);
    ro.xy=turnT(ro.xy,hullPose.z); dir.xy=turnT(dir.xy,hullPose.z);
    float3 hull;
    float d=ShipHit(ro,dir,t,flash,eye,rd,hull);
    float3 col=oceanT(eye,rd,t,flash,d,hull);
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
// Starboard longitudinal section through the solver, in display colours.
// One scale for both axes, 10 m grid, velocity endpoints at +/-6 m/s.
float3 seaSection(float2 pos)
{
    float metres = 174.0 / shot.y;
    float2 zy = (pos - 0.5 * shot.yz) * float2(metres, -metres) + float2(0, 8);
    float3 p = float3(21, zy.y, zy.x);
    float3 color = float3(0.027, 0.060, 0.117);
    if (p.y >= -19 && p.y <= 43)
    {
        float fill = seaVolume(p, seaFill);
        float vy = seaVolume(p, seaVertical);
        float spray = seaVolume(p, seaSpray);
        float3 slow = float3(0.066, 0.347, 0.554);
        float3 fast = vy < 0 ? float3(0.135, 0.285, 0.965) : float3(0.03, 0.92, 0.79);
        float3 fluid = lerp(slow, fast, saturate(abs(vy) / 6.0));
        color = lerp(color, fluid, saturate(fill * 1.4));
        float contour = 1.0 - smoothstep(0.1 * metres, 0.5 * metres, abs(fill - 0.5));
        color = lerp(color, float3(0.57, 0.91, 1.0), contour * 0.78);
        color = lerp(color, float3(1.0, 0.947, 0.791), sqrt(saturate(5.0 * spray)));
    }
    float2 grid = abs(zy - round(zy / 10.0) * 10.0);
    float ink = 1.0 - smoothstep(0.0, metres, min(grid.x, grid.y));
    return lerp(color, float3(0.53, 0.69, 0.80), 0.19 * ink);
}

// All spatial samples share a single physics instant, including at camera cuts.
float4 PS(float4 pos:SV_Position):SV_Target {
    [branch]
    if (earRight.w > 0.5 && cameraAngles.w > 0.0)
        return float4(seaSection(pos.xy), 1);
    uint count=(uint)clamp(shot.w,1,4);
    float3 sum=0;
    [loop] for(uint i=0;i<count;i++) {
        float phase=(i+.5)/count;
        float2 offset=float2(phase-.5,((i*(count==3?2:3)+(count==3?1:0))%count+.5)/count-.5);
        sum+=sampleStorm(pos.xy+offset,shot.x);
    }
    return float4(pow(sum/count,1/2.2),1);
}
