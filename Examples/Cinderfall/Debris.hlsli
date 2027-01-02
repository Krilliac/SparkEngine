// Intersect the tile's candidate Jolt bodies in their own local frames.
struct Shard {
    float3 center; float halfLength;
    float4 rotation;
    float halfWidth, halfDepth, material, heat;
};
StructuredBuffer<Shard> bodies : register(t0);
StructuredBuffer<uint> tiles : register(t1);
StructuredBuffer<Shard> previousBodies : register(t2);

float3 orient(float3 v,float4 q)
{
    return v+2*cross(q.xyz,cross(q.xyz,v)+q.w*v);
}

bool debris(float3 ro,float3 rd,uint tile,inout float depth,out float3 color,
            out float3 normal,out float3 previousPoint,out bool existed)
{
    color=0;
    normal=previousPoint=0;
    existed=false;
    uint winner=0;
    float3 face=0, surface=0;
    bool hit=false;
    // One bit per body, emitted in parallel by the tile culling compute pass.
    // Read every word even in crowded tiles. There is no per-tile list limit.
    uint word=0, bits=0;
    [loop] while(word<256 || bits!=0){
        if(bits==0){
            bits=tiles[tile*256+word++];
            continue;
        }
        uint index=(word-1)*32+firstbitlow(bits);
        bits&=bits-1;
        Shard s=bodies[index];
        float4 inv=float4(-s.rotation.xyz,s.rotation.w);
        float3 o=orient(ro-s.center,inv);
        float3 d=orient(rd,inv);
        float3 extent=float3(s.halfLength,s.halfWidth,s.halfDepth);
        float3 r=lerp(-1.,1.,step(0.,d))/max(abs(d),.000001);
        float3 nearT=-o*r-extent*abs(r);
        float3 farT=-o*r+extent*abs(r);
        float enter=max(nearT.x,max(nearT.y,nearT.z));
        float leave=min(farT.x,min(farT.y,farT.z));
        if(enter<=.045 || enter>=depth || leave<enter)continue;
        // Clip the four edges along the long axis.
        float3 p=(o+d*enter)/extent;
        float2 v=d.yz/extent.yz;
        float2 a=float2(p.y+p.z,p.y-p.z);
        float2 b=float2(v.x+v.y,v.x-v.y);
        float2 invB=lerp(-1.,1.,step(0.,b))/max(abs(b),.000001);
        float cut=s.material<1.5?1.68:1.40;
        float2 lo=-a*invB-cut*abs(invB), hi=-a*invB+cut*abs(invB);
        float delta=max(0,max(lo.x,lo.y));
        if(delta>min(hi.x,hi.y) || enter+delta>leave || enter+delta>=depth)continue;
        depth=enter+delta;
        surface=(o+d*depth)/extent;
        face=delta>0 ? float3(0,sign(surface.yz)/extent.yz) : -sign(d)*step(enter,nearT);
        winner=index;
        hit=true;
    }
    if(hit){
        Shard s=bodies[winner];
        float3 p=ro+rd*depth;
        float grain=noise3(surface*13);
        float3 n=normalize(orient(normalize(face)+.12*(grain-.5),s.rotation));
        normal=n;
        // Reproject the actual local hit, including angular velocity and
        // clipped corners. The sampler gives unborn bodies zero half-length.
        Shard old=previousBodies[winner];
        existed=old.halfLength>0;
        float3 localHit=surface*float3(old.halfLength,old.halfWidth,old.halfDepth);
        previousPoint=old.center+orient(localHit,old.rotation);
        float3 l=normalize(originRelic-p);
        float rim=pow(1-saturate(dot(-rd,n)),3);
        float key=saturate(dot(n,l));
        float3 fire=float3(1,.29,.042);
        float3 sky=float3(.17,.34,.63);
        float3 light=fire*(.09+key*1.56+.58*saturate(-n.y))+sky*(.12+.9*saturate(n.y));
        if(s.material<1.5){
            float3 reflection=reflect(rd,n);
            float trim=smoothstep(.49,.65,abs(surface.y));
            float marks=step(.82,cos(surface.x*49))*smoothstep(.12,.46,abs(surface.y));
            float3 metal=lerp(float3(.051,.038,.031),float3(1,.53,.13),saturate(trim+marks));
            float glint=pow(saturate(dot(reflection,l)),12)*11+pow(saturate(reflection.y),9)*4;
            color=metal*(light+glint)+fire*(.19+rim+trim*.79)*s.heat*3.4+rim*sky;
        }else{
            float fault=1-smoothstep(.02,.12,abs(grain-.49));
            float variation=cfHash(float3(winner,.37,2.3));
            color=light*(.045+.14*grain)+fire*s.heat*(.07+.57*fault+rim*.74)*(.09+.89*variation)+sky*rim*.14;
        }
    }
    return hit;
}
