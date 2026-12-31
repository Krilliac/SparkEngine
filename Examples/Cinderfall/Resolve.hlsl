// Resolve in scene-referred linear light. No display-encoded radiance,
// shutter blur or bloom can feed back into temporal history.
cbuffer Shot : register(b0)
{
    float4 shot;
    float4 temporal;
}
Texture2D<float4> radiance : register(t0);
Texture2D<float4> motion   : register(t1); // pixels to previous frame, depth, expected previous depth
Texture2D<float4> history  : register(t2);
#include "Display.hlsli"

int2 bounded(int2 p)
{
    return clamp(p,int2(0,0),int2(shot.yz)-1);
}
float luma(float3 c)
{
    return dot(c,float3(.2126,.7152,.0722));
}
float3 toYCoCg(float3 c)
{
    return float3(dot(c,float3(.25,.5,.25)),.5*(c.r-c.b),.5*c.g-.25*(c.r+c.b));
}
float3 fromYCoCg(float3 c)
{
    return float3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);
}

// Depth-test each bilinear tap. A nonpositive expected depth marks a
// newly emitted body or a camera cut.
float3 accumulate(int2 p,float4 flow,float4 scene)
{
    float2 prev=float2(p)+flow.xy;
    if(temporal.z<.5 || flow.w<=0 || any(prev<0) || any(prev>shot.yz-1))
        return scene.rgb;

    int2 base=int2(floor(prev));
    float2 f=frac(prev);
    float4 weighted=0;
    [unroll] for(int i=0;i<4;++i){
        int2 delta=int2(i&1,i>>1);
        float2 w=lerp(1-f,f,float2(delta));
        float4 tap=history.Load(int3(bounded(base+delta),0));
        float dz=abs(tap.a-flow.w)/(.012+.013*flow.w);
        float weight=w.x*w.y*(1-smoothstep(.5,1.,dz));
        weighted+=float4(tap.rgb,1)*weight;
    }
    if(weighted.a<.15)return scene.rgb;

    // Clip disocclusions and rapidly changing emissive detail in YCoCg.
    float3 current=toYCoCg(scene.rgb);
    float3 lo=current,hi=current;
    [unroll] for(int y=-1;y<=1;++y){
        [unroll] for(int x=-1;x<=1;++x){
            float3 tap=toYCoCg(radiance.Load(int3(bounded(p+int2(x,y)),0)).rgb);
            lo=min(lo,tap);
            hi=max(hi,tap);
        }
    }
    float3 old=toYCoCg(weighted.rgb/weighted.a);
    float mismatch=abs(current.x-old.x)/(.07+max(current.x,old.x));
    float trust=weighted.a*(1-smoothstep(.13,.88,mismatch))*(1-scene.a);
    float feedback=lerp(.83,.48,saturate(length(flow.xy)/16.));
    return max(0,fromYCoCg(lerp(current,clamp(old,lo,hi),feedback*trust)));
}

// Restrict the shutter to surfaces with comparable depth and velocity.
// The scene has integrated part of the shutter already at quality 2.
float3 shutter(int2 p,float4 flow,float3 center)
{
    float speed=length(flow.xy);
    if(speed<1.1 || flow.w<=0 || temporal.z<.5)return center;
    float2 path=flow.xy*min(shot.w>=2?.39:.52,32./speed);
    float4 sum=float4(center,1)*2;
    [unroll] for(int i=-4;i<=4;++i){
        if(i==0)continue;
        int2 q=bounded(p+int2(round(path*(i/8.))));
        float3 tap=motion.Load(int3(q,0)).xyz;
        float dz=abs(tap.z-flow.z)/(.04+.07*flow.z);
        float dv=length(tap.xy-flow.xy)/(3.+.6*speed);
        float weight=saturate(1-dz)*saturate(1-dv)*(1-.1*abs(i));
        sum+=weight*float4(radiance.Load(int3(q,0)).rgb,1);
    }
    return lerp(center,sum.rgb/sum.a,smoothstep(1.1,4.,speed));
}

// Tapered-disc highlight scatter in scene light. A soft knee leaves
// enough contrast between cooled masonry and molten seams.
float3 bloom(int2 p)
{
    float3 sum=0;
    float weight=0;
    float2 axis=float2(1.,0.);
    [loop] for(int i=0;i<32;++i){
        float r=(i+.5)/32.;
        float radius=max(1.,shot.z*(.001+.029*r*r));
        int2 q=bounded(p+int2(round(radius*axis)));
        float3 tap=radiance.Load(int3(q,0)).rgb;
        float bright=max(tap.r,max(tap.g,tap.b));
        float w=1.-.65*r;
        sum+=w*min(tap,16.)*smoothstep(.75,2.8,bright);
        weight+=w;
        axis=float2(-.73736888*axis.x-.67549029*axis.y,.67549029*axis.x-.73736888*axis.y);
    }
    return .092*sum/weight;
}

// A negative history alpha at (0,0) carries the adapted exposure into the
// next frame and fails the depth test. All pixels use the same exposure.
float adapt(float previous)
{
    float meter=0;
    [loop] for(int y=0;y<18;++y){
        [loop] for(int x=0;x<32;++x){
            int2 q=int2((float2(x,y)+.5)*shot.yz/float2(32,18));
            meter+=log2(clamp(luma(radiance.Load(int3(q,0)).rgb),.025,8.));
        }
    }
    float average=exp2(meter/(32.*18.));
    float target=clamp(.68*pow(.145/average,.38),.33,.86);
    float rate=target<previous?6.5:1.6;
    return lerp(previous,target,1-exp(-rate*clamp(shot.x-temporal.x,0.,.25)));
}

struct ResolveOutput
{
    float4 display : SV_Target0;
    float4 nextHistory : SV_Target1;
};
ResolveOutput PS(float4 pixel : SV_Position)
{
    int2 p=int2(pixel.xy);
    float4 flow=motion.Load(int3(p,0));
    float4 scene=radiance.Load(int3(p,0));
    float3 stable=accumulate(p,flow,scene);
    float exposure=.68;
    [branch] if(temporal.z>.5)
        exposure=clamp(-history.Load(int3(0,0,0)).a,.33,.86);
    ResolveOutput result;
    result.nextHistory=float4(stable,flow.z);
    [branch] if(all(p==0))result.nextHistory.a=-adapt(exposure);
    float3 color=shutter(p,flow,stable)+bloom(p);
    float fade=smoothstep(0.,.56,shot.x)*(1-smoothstep(23.4,24.,shot.x));
    color=DisplayColor(color*exposure*fade,temporal.y);
    if(temporal.y<.5){
        float noise=frac(52.982*frac(dot(pixel.xy,float2(.06711056,.00583715))));
        color+=(noise-.5)/255.;
    }
    result.display=float4(color,1);
    return result;
}
