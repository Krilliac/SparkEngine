// One lane per 25 cm square at y=0. Projected along the wind, the same
// coordinates index falling water and the surface response, even in free flight.
static const uint Grid = 384;
static const float2 Drift = float2(.162,.041);
static const float3 Fall = float3(Drift.x,-1,Drift.y);
struct Lane
{
    float3 hit;
    uint normal;
    float speed, age, spacing, size;
};
RWStructuredBuffer<Lane> Contacts : register(u1);
StructuredBuffer<Lane> Drops : register(t6);

[numthreads(8,8,1)]
void RainCS(uint3 id : SV_DispatchThreadID)
{
    uint index=id.y*Grid+id.x;
    Lane lane=(Lane)0;
    float seed=Hash(float3(id.xy,41));
    if(seed<Rain())
    {
        float2 anchor=(float2(id.xy)+.06+.88*float2(Hash(float3(id.xy,3)),Hash(float3(id.xy,4))))*.25-48;
        float3 origin=float3(anchor.x,0,anchor.y)-Fall*21;
        RayDesc ray={origin,.001,Fall,25};
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(Scene,0,255,ray);
        while(q.Proceed())
        {
            if(q.CandidateType()==CANDIDATE_NON_OPAQUE_TRIANGLE &&
               AcceptSurface(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics(),-1.0))
                q.CommitNonOpaqueTriangleHit();
        }
        if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT)
        {
            uint k=3*q.CommittedPrimitiveIndex();
            Vertex a=Mesh[k];
            float3 n=normalize(cross(Mesh[k+1].p-a.p,Mesh[k+2].p-a.p));
            if(dot(n,Fall)>0)n=-n;
            uint3 enc=uint3(saturate(n*.5+.5)*255+.5);
            lane.normal=enc.x|(enc.y<<8)|(enc.z<<16)|(a.material<<24);
            lane.hit=origin+Fall*q.CommittedRayT();
            lane.size=.38+.62*Hash(float3(id.xy,7));
            lane.speed=5.3+4.6*lane.size;
            lane.spacing=5.35+1.55*Hash(float3(id.xy,6));
            // Phase depends only on world coordinates, never on the eye or
            // on the distance to the receiver. Y rises reset at the emitter.
            float phase=Hash(float3(id.xy,9))+(Time-34)*lane.speed/lane.spacing;
            lane.age=frac(phase+lane.hit.y/lane.spacing)*lane.spacing/lane.speed;
            // During onset the lane can become active partway through a
            // period. Mark the previous contact as dry until the first hit.
            if(seed>=smoothstep(34,37,Time-lane.age))lane.normal|=0x80000000u;
        }
    }
    Contacts[index]=lane;
}

float Puddle(float3 p)
{
    float basin=Noise(float3(p.x*.53,5,p.z*.53))+.19*Noise(p*2.8)-.19*p.y;
    return smoothstep(.56,.69,basin)*smoothstep(34.4,39.6,Time);
}

float2 ImpactWaves(float3 p)
{
    if(Time<=34 || (Flags&260))return 0;
    int2 cell=int2(floor((p.xz+Drift*p.y+48)*4));
    float2 slope=0;
    [unroll]for(int z=-1;z<=1;z++)
    [unroll]for(int x=-1;x<=1;x++)
    {
        int2 q=cell+int2(x,z);
        if(any(q<0)||any(q>=int(Grid)))continue;
        Lane lane=Drops[q.y*Grid+q.x];
        if(lane.size==0 || (lane.normal>>24)!=0 || lane.age>.45 || lane.age>Time-34)continue;
        float2 v=p.xz-lane.hit.xz;
        float radius=length(v);
        float phase=radius-.48*lane.age;
        float train=sin(phase*126)*exp(-abs(phase)*43);
        slope+=lane.size*train*v/max(radius,.001)*(1-smoothstep(.12,.45,lane.age))
             *(1-smoothstep(.16,.24,radius))*(1-smoothstep(.026,.10,abs(p.y-lane.hit.y)));
    }
    return slope;
}

struct WetVertex
{
    float4 pos:SV_Position;
    float3 world:TEXCOORD0;
    float2 uv:TEXCOORD1;
    float2 strength:TEXCOORD2;
};

WetVertex RainVS(uint v:SV_VertexID,uint index:SV_InstanceID)
{
    WetVertex o=(WetVertex)0;
    o.pos=float4(0,0,-1,1);
    Lane lane=Drops[index];
    if(lane.size==0)return o;
    uint piece=v/6;
    bool bead=piece>=4;
    float3 p,axis;
    float width,alpha;
    if(!bead)
    {
        float y=(piece+1)*lane.spacing-lane.age*lane.speed;
        p=lane.hit-y*Fall;
        if(p.y>21)return o;
        axis=Fall*min(y,.019*lane.speed);
        width=.0042*lane.size;
        alpha=.34*lane.size;
    }
    else
    {
        float t=lane.age;
        if((Flags&256)||(lane.normal&0x80000000u)||t>Time-34||t>.38)return o;
        uint material=lane.normal>>24;
        float3 n=normalize(float3((lane.normal&255),((lane.normal>>8)&255),((lane.normal>>16)&255))/127.5-1);
        float2 key=float2(index%Grid,index/Grid);
        float angle=piece*2.39996+6.283*Hash(float3(key,33));
        float3 tangent=normalize(cross(n,abs(n.y)<.9?float3(0,1,0):float3(1,0,0)));
        float3 dir=cos(angle)*tangent+sin(angle)*cross(n,tangent);
        float energy=lane.size*(material==0?.83+.57*Puddle(lane.hit):material==11||material==20?.74:1);
        float3 launch=(n*(.79+.59*Hash(float3(key,piece)))+dir*(.57+.48*Hash(float3(key,piece+19)) ))*energy;
        p=lane.hit+n*.008+launch*t-float3(0,4.905*t*t,0);
        if(dot(p-lane.hit,n)<0||p.y<lane.hit.y-.14)return o;
        axis=(launch-float3(0,9.81*t,0))*.019+float3(0,.003,0);
        width=.009*lane.size;
        alpha=.84*(1-smoothstep(.12,.36,t));
    }
    float3 delta=p-Eye;
    float viewZ=dot(delta,Forward);
    if(viewZ<.3 || viewZ>52)return o;
    uint j=v%6;
    float2 corner=float2(j==1||j==2||j==4?1:-1,j==2||j==4||j==5?1:-1);
    float3 side=cross(axis,delta);
    side*=rsqrt(max(1e-12,dot(side,side)));
    float pixel=2*viewZ*TanHalf/Resolution.y;
    float support=max(width,pixel*.76);
    alpha*=min(1,width/support)*smoothstep(.35,2,viewZ)*(1-smoothstep(19,52,viewZ));
    float3 w=p+axis*(corner.y*.5-.5)+side*corner.x*support;
    delta=w-Eye;
    float z=dot(delta,Forward);
    o.pos=float4(dot(delta,Right)/(TanHalf*Aspect),dot(delta,Up)/TanHalf,.5*z,z);
    o.world=w;
    o.uv=corner;
    o.strength=float2(alpha,bead?1:0);
    return o;
}

float4 RainPS(WetVertex input):SV_Target
{
    float depth=Radiance.Load(int3(input.pos.xy,0)).a;
    float distanceToEye=length(input.world-Eye);
    clip(depth+.004-distanceToEye);
    float coverage=saturate(1-dot(input.uv,input.uv));
    float3 rgb=lerp(float3(.70,.82,.93),float3(.91,.96,1),input.strength.y);
    rgb+=Flash()*.68;
    if(HDR==1)
    {
        float3 rec2020=mul(float3x3(.627404,.329283,.043313,.069097,.919540,.011363,.016391,.088013,.895596),rgb);
        rgb=ST2084(rec2020*220);
    }
    else if(HDR==2)rgb*=2.75;
    return float4(rgb,coverage*input.strength.x);
}
