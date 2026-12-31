cbuffer Shot : register(b0) {float4 shot; float4 temporal;}
struct Shard {float3 center; float halfLength; float4 rotation; float halfWidth,halfDepth,material,heat;};
StructuredBuffer<Shard> bodies : register(t0);
RWStructuredBuffer<uint> bits : register(u0);
RWStructuredBuffer<uint> sparks : register(u1);
static const float3 originRelic=float3(0,5,0);
float2 rot(float2 v,float t) {float s,c;sincos(t,s,c);return float2(c*v.x-s*v.y,s*v.x+c*v.y);}

float4 project(float3 p,float t)
{
    float approach=smoothstep(0.,8.8,t);
    float escape=smoothstep(10.,17.8,t);
    float drift=smoothstep(17.,24.,t);
    float radius=16.7-10.55*approach+7.25*escape+2.1*drift;
    float angle=-.26+.92*smoothstep(.0,9.3,t)-.82*smoothstep(9.3,18.6,t)-.24*drift;
    float2 path=rot(float2(0,-radius),angle);
    float3 ro=float3(path.x,1.84+3.96*approach-2.42*escape+2.6*drift,path.y);
    float3 aim=float3(0,3.35+1.67*smoothstep(0.,6.8,t)-.24*escape-1.1*drift,0);
    float lens=1.45+.36*approach-.35*escape;
    float impact=t-16.-length(ro-originRelic)/24.;
    float shake=.024*exp(-abs(t-16.12)*6.)+.13*smoothstep(-.07,.04,impact)*exp(-max(0,impact)*2.85);
    aim.xy+=shake*float2(sin(36*t+.23)*.74+sin(23*t)*.26,cos(31*t)+.25*sin(47*t));
    float3 f=normalize(aim-ro), r=normalize(cross(float3(0,1,0),f));
    float3 q=p-ro;
    return float4(dot(q,r),dot(q,cross(f,r)),dot(q,f),lens);
}

[numthreads(64,1,1)]
void Clear(uint3 id:SV_DispatchThreadID)
{
    uint i=id.x+id.y*4194240u;
    uint2 size=uint2(shot.yz);
    uint2 tiles=(size+15)/16;
    if(i<tiles.x*tiles.y*256) bits[i]=0;
    if(i<size.x*size.y) sparks[i]=0;
}

// Each tile owns a bit for every shard. No per-tile allocation or overflow.
[numthreads(64,1,1)]
void Cull(uint3 id:SV_DispatchThreadID)
{
    uint i=id.x;
    if(shot.x<16 || i>=8192)return;
    Shard s=bodies[i];
    if(s.halfLength<=0)return;
    float radius=length(float3(s.halfLength,s.halfWidth,s.halfDepth))+.0001;
    float2 low=shot.yz,high=0;
    int samples=shot.w>=2 ? 4:1;
    [loop] for(int j=0;j<samples;j++){
        float4 p=project(s.center,shot.x+(samples==1?0.:(j-1.5)/480.));
        if(p.z+radius<=0)continue;
        if(p.z<=radius){low=0;high=shot.yz;break;}
        float2 uv=p.xy/p.z;
        float2 pixel=.5*(shot.yz+uv*float2(1,-1)*shot.z*p.w);
        float2 extent=.5*shot.z*p.w*radius*(1+abs(uv))/(p.z-radius)+2;
        low=min(low,pixel-extent);
        high=max(high,pixel+extent);
    }
    uint2 begin=uint2(max(0.,low)/16.);
    uint2 end=uint2(ceil(clamp(high,0.,shot.yz)/16.));
    uint stride=(uint(shot.y)+15)/16;
    for(uint y=begin.y;y<end.y;++y)
        for(uint x=begin.x;x<end.x;++x)
            InterlockedOr(bits[(y*stride+x)*256+i/32],1u<<(i%32));
}

float rnd(uint x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return float((x^(x>>16))&0xffffffu)/16777216.;
}

// Immutable launch parameters make direct seeking and replay deterministic.
// Nearest depth wins atomically. The scene pass then occludes buried embers.
[numthreads(64,1,1)]
void Particles(uint3 id:SV_DispatchThreadID)
{
    uint i=id.x;
    if(i>=131072 || shot.x<16.)return;
    float a=rnd(i*7+1)*6.2831853;
    float b=rnd(i*7+2)*2.-1.;
    float k=rnd(i*7+3);
    float age=shot.x-16.-rnd(i*7+4)*(.11+2.2*k*k);
    if(age<0. || age>3.5)return;
    float3 dir=float3(cos(a)*sqrt(1-b*b),b,sin(a)*sqrt(1-b*b));
    float3 launch=originRelic;
    if(i>=49152){
        Shard parent=bodies[i%8192];
        if(parent.halfLength<=0)return;
        launch=parent.center;
    }
    float3 p=launch+dir*(i<49152 ? .2+age*(5.+13.*k) : age*(.15+1.4*k));
    p.y+=age*(3.4-3.2*age);
    if(p.y<-.4)return;
    float4 clip=project(p,shot.x);
    if(clip.z<.25)return;
    int2 pix=int2(floor(.5*(shot.yz+clip.xy*float2(1,-1)*shot.z*clip.w/clip.z)));
    if(any(pix<0)||any(pix>=int2(shot.yz)))return;
    float intensity=(.026+1.6*pow(rnd(i*7+5),9.))*exp(-1.56*age)*smoothstep(0.,.064,age);
    uint packed=((65535u-uint(min(127.,length(clip.xyz))*512.))<<16)|uint(1024.*intensity);
    InterlockedMax(sparks[pix.y*uint(shot.y)+pix.x],packed);
}
