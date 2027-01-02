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


float4 CloudTex(float2 uv){return Field.SampleLevel(WrapSampler,uv,0);}
#include "Planet.hlsli"

[numthreads(8,8,1)]
void AtlasCS(uint3 id:SV_DispatchThreadID)
{
    Foci[id.xy]=Atlas((id.xy+.5)/float2(512,1024));
}
float3 Pigment(uint t)
{
    return pow(float3((t>>16)&255,(t>>8)&255,t&255)/255.,2.2);
}
// Cut through billboard-like pine sheets on the branch's local axes.
// The same predicate filters primary, shadow and reflected rays.
bool Keep(uint id,float2 uv)
{
    Vertex a=Mesh[id*3];
    if(a.material!=3)return true;
    float dist=length(a.p);
    if(dist>800)return true;
    float2 st=(a.tint&0x80000000u)?uv:uv.yx;
    float x=st.x+.57*st.y, y=st.y;
    float seed=Hash(float3((a.tint & 0xffffffu)%109,(a.tint>>24)&127u,23));
    float shoot=(x-y*.24)*(8+seed*6)+seed*3;
    float taper=1-abs(frac(shoot)*2-1);
    float feather=1-abs(frac(4.75*shoot-.77*y)*2-1);
    float limit=.048+.49*taper+.34*feather;
    // Keep the branch spine continuous as unresolved needles merge into sprays.
    float fade=smoothstep(12,170,dist);
    float tufts=abs(frac(4.7*x+seed*3.4+.38*y)-.5)*2;
    float silhouette=.44+.32*tufts+.18*taper;
    float extent=lerp(limit,silhouette,fade);
    if(dist<75){
        // Break up the perfectly straight outer edge and leave narrow gaps
        // between successive fans. All offsets are fixed in branch space.
        float lateral=x-.32*y;
        float tier=8+floor(7*seed);
        float node=lateral*tier+seed+.14*sin(42*lateral+seed*27);
        float pick=Hash(float3(floor(node),seed,17));
        float frond=1-abs(2*frac(node)-1);
        float bristle=1-abs(2*frac(node*(4+floor(pick*4))+.56*y)-1);
        float reach=(.16+.49*frond+.37*bristle)*(.68+.52*pick);
        float outside=saturate((x+.43*y-.74)*3.85);
        reach*=1-outside*.47;
        extent=lerp(reach,extent,smoothstep(22,75,dist));
    }
    return y < lerp(extent,1.01,smoothstep(360,790,dist));
}
float SunVisibility(float3 p,float3 n,float3 l,float dist)
{
    if((Flags&64)||dist>35000)return 1;
    float bias=clamp(dist*.000025,.004,.25);
    RayDesc r={p+n*bias,bias*.4,l,14000};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){
        if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?.035:1;
}

// Resolve the wave along its travel direction. A pixel covers a long strip of
// sea at grazing angles. Carry unresolved slope variance into the sun lobe.
float3 WaveNormal(float3 d, float2 p, float pixel, out float roughness)
{
    float wind = saturate(Wind * .54);
    float2 slope = 0;
    float2 axis = float2(.852, .524);
    float k = .22;
    float amplitude = lerp(.031, .059, wind);
    float variance = .0013;
    float2 field = WeatherMap(p - float2(.77, -.26) * Time * Wind, 32).rg - .5;
    // Short crosswinds break long swell crests into irregular patches.
    // Use a separate travelling field so ripples move across the swell.
    float2 drift = float2(.47, .29) * Time * (.34 + .66 * Wind);
    float2 chop = WeatherMap(p - drift, 5.6).rg - .5;
    float2 q = p + field * 6.8 + chop * 1.48;
    float projected = 1 / max(.017, -d.y);
    [unroll] for (int i = 0; i < 9; ++i)
    {
        float stretch = (abs(dot(axis, d.xz)) + .19) * projected;
        float span = k * pixel * sqrt(1 + stretch * stretch);
        float resolved = 1 - smoothstep(.57, 2.41, span);
        float speed = sqrt(9.81 * k) * (.72 + .28 * Wind);
        float crossPhase = dot(q, float2(axis.y, -axis.x)) * k * .41 + .36 * speed * Time;
        float phase = dot(axis, q) * k - speed * Time + 1.13 * sin(crossPhase);
        slope += amplitude * resolved * axis * (cos(phase) + .21 * cos(2 * phase));
        variance += .5 * amplitude * amplitude * (1 - resolved * resolved);
        axis = mul(float2x2(.376, -.927, .927, .376), axis);
        amplitude *= .922;
        k *= 1.976;
    }
    float2 shortWind = WeatherMap(p + drift.yx * .63 + chop * .59, 1.85).rg - .5;
    float2 ruffles = WeatherMap(p - drift * .47 + shortWind * .17, .39).rg - .5;
    float2 keepBands = 1 - smoothstep(float2(.12,.024),float2(.92,.21),pixel * projected);
    float exposure = (.78 + .51 * wind) * saturate(.63 + 1.7 * field.x);
    slope += exposure * (.132 * chop * (1-smoothstep(.5,3.4,pixel*projected)) +
                          .17 * shortWind * keepBands.x + .19 * ruffles * keepBands.y);
    variance += exposure * exposure * dot(float2(.00053,.00065),1-keepBands*keepBands);
    roughness = sqrt(variance);
    slope *= .94 + .57 * field.y;
    return normalize(float3(-slope.x, 1, -slope.y));
}

float3 BayReflection(float3 p, float3 reflected, float depth)
{
    float3 sky = min(SkyReflection(reflected), 3);
    float weight = (1 - smoothstep(380, 640, Eye.y)) * (1 - smoothstep(3900, 5500, depth));
    if (weight <= 0)
        return sky;
    RayDesc ray = {p - Eye + float3(0, .05, 0), .055, reflected, 10500};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene, 0, 255, ray);
    while (q.Proceed())
    {
        if (Keep(q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return sky;
    uint id = 3 * q.CommittedPrimitiveIndex();
    float2 uv = q.CommittedTriangleBarycentrics();
    Vertex a = Mesh[id], b = Mesh[id + 1], c = Mesh[id + 2];
    float3 w = float3(1 - uv.x - uv.y, uv);
    float3 land = Pigment(a.tint) * w.x + Pigment(b.tint) * w.y + Pigment(c.tint) * w.z;
    float3 normal = a.n * w.x + b.n * w.y + c.n * w.z;
    float t = q.CommittedRayT();
    float lit = saturate(dot(normal, Sun)) * CloudShadow(p + t * reflected);
    land *= float3(.34, .46, .65) + float3(2.92, 2.39, 1.65) * lit;
    return lerp(sky, land, weight * exp(-.00013 * t));
}

// The submerged terrain is in the same camera-relative BLAS. A short
// refracted ray measures the optical path and finds the moving foam edge.
float3 BayFloor(float3 p, float3 d, float3 n, float depth, float visibility, float3 water, out float foam)
{
    foam = 0;
    float weight = 1 - smoothstep(680, 1510, depth);
    if (weight <= 0)
        return water;
    float3 transmitted = refract(d, n, .7502);
    if (transmitted.y >= 0)
        return water;
    RayDesc ray = {p - Eye, .002, transmitted, 28};
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(Scene, 0, 255, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return water;
    float path = q.CommittedRayT();
    float height = -transmitted.y * path;
    float2 bottom = p.xz + path * transmitted.xz;
    float4 sand = WeatherMap(bottom, 3.25);
    float3 through = exp(-float3(.31, .134, .105) * (path + 1.37 * height));
    float3 seabed = lerp(float3(.085, .105, .077), float3(.63, .49, .29), sand.r);
    seabed *= (.29 + .95 * visibility) * (.88 + .36 * sand.g);
    float4 wash = WeatherMap(p.xz - float2(.24, .13) * Time, 1.09);
    float breaking = .33 + .19 * sin(Time * 2.3 + 6.2 * sand.g) + .41 * (wash.r - .5);
    float edge = 1 - smoothstep(0, .46, abs(height - breaking));
    edge *= 1 - smoothstep(.061, .52, depth * (2 * TanHalf / Resolution.y));
    foam = weight * edge * (.14 + .65 * smoothstep(.41, .76, wash.g + .22 * wash.b));
    return lerp(water, seabed, through * weight * (1 - smoothstep(19, 28, path)));
}

float3 Sea(float3 d, float3 p, float depth)
{
    float roughness;
    float3 n = WaveNormal(d, p.xz, depth * (2 * TanHalf / Resolution.y), roughness);
    float3 reflected = reflect(d, n);
    reflected.y = abs(reflected.y);
    float3 sky = BayReflection(p, reflected, depth);
    float visibility = SunVisibility(p - Eye, n, Sun, depth) * CloudShadow(p);
    float jade = WeatherMap(p.xz, 394).r;
    float3 water = lerp(float3(.003, .022, .052), float3(.009, .137, .144), jade * jade);
    float foam;
    water = BayFloor(p, d, n, depth, visibility, water * (.56 + visibility), foam);

    // GGX sun reflection with Smith masking at the grazing horizon.
    float nv = saturate(dot(-d, n));
    float nl = saturate(dot(Sun, n));
    float3 h = normalize(Sun - d);
    float nh = saturate(dot(n, h));
    float a2 = roughness * roughness;
    float den = 1 + (a2 - 1) * nh * nh;
    float distribution = a2 / (3.14159 * den * den);
    float mask = nl * sqrt(a2 + (1 - a2) * nv * nv) + nv * sqrt(a2 + (1 - a2) * nl * nl);
    float glint = distribution * nl * WaterFresnel(dot(Sun, h)) / max(.01, 2 * mask);
    float fresnel = WaterFresnel(nv) * (1 - .86 * roughness);
    float3 surface = lerp(water, sky, fresnel) + float3(1, .79, .52) * visibility * min(14, 9 * glint);
    return lerp(surface, float3(.67, .78, .81) * (.62 + .87 * visibility), foam);
}

// Perturb a shading normal only in its tangent plane. Each band fades as the
// projected pixel grows larger than the stone chips, cracks or soil grains.
void GroundDetail(float3 p, float3 d, float distanceToHit, uint m, inout float3 albedo, inout float3 n)
{
    float pixel = distanceToHit * (2 * TanHalf / Resolution.y);
    float footprint = pixel / max(.18, dot(-d, n));
    float3 bump = 0;
    if (m == 2)
    {
        float coarse = Billow(p * float3(7, 1.4, 7)) - .5;
        float bark = Billow(p * float3(31, 3.4, 31) + coarse);
        float close = 1 - smoothstep(.007, .049, footprint);
        float filament = Billow(p*float3(111,14,111) + 1.2*bark) - .5;
        float fissure = 1 - smoothstep(.016, .108, abs(bark + .19*filament - .51));
        albedo *= 1 + .72 * filament * (1-smoothstep(.003,.016,footprint));
        float lichen = smoothstep(.59, .86, Billow(p * 3.1) + .31 * coarse);
        albedo *= 1 + coarse * .57 + close * (.12 - .56 * fissure);
        albedo = lerp(albedo, float3(.109, .124, .045), lichen * .61);
        bump = float3(bark - .5, coarse * .24, fissure - .27) * (.42 * close);
    }
    else
    {
        if (m == 0) SubalpineForest(p, footprint, albedo, n);
        if (m == 0 && (p.y > 260 || n.y < .87))
            AlpineSurface(p, float3(0, 1, 0), footprint, albedo, n);
        float4 mottle = WeatherMap(p.xz + float2(.34, -.29) * p.y, 12);
        float clumps = 1 - smoothstep(.61, 4.5, footprint);
        albedo *= 1 + clumps * (.81 * (mottle.r - .5) + .34 * (mottle.b - .6));
        if (m == 0)
        {
            // Darker wet sand on the same waterline used by Flight.
            float wet = 1 - smoothstep(.14, 1.27, p.y + .95 * (mottle.g - .5));
            albedo *= 1 - .44 * wet;
        }
        [branch] if (footprint < .63)
        {
            float3 q = p + .078 * (mottle.rgb - .5);
            float3 grit = float3(Billow(q * 4.8), Billow(q * 14.1), Billow(q * 67.3)) - .5;
            grit *= 1 - smoothstep(float3(.067, .022, .004), float3(.63, .109, .021), footprint);
            float fracture = 1 - smoothstep(.016, .096, abs(grit.x + .24 * grit.y));
            float stone = m == 1 ? 1 : 1 - smoothstep(.46, .86, n.y);
            float chip = stone * (1 - smoothstep(.03, .25, footprint));
            albedo *= clamp(1 + dot(grit, float3(.49, .54, .61)) - .39 * chip * fracture, .29, 1.71);
            bump = float3(grit.y + grit.z, chip * (fracture - .28), grit.x - grit.z) * (.32 + .18 * stone);
        }
        [branch] if (m == 0 && footprint < .094 && abs(p.x) < 5 && abs(p.z) < 85)
        {
            // Follow Alpine::Path. Let small gravel and moss interrupt the
            // interpolated dirt edge between the actual scattered rocks.
            float2 uv = p.xz + .146 * (mottle.rg - .5);
            float2 warp = WeatherMap(uv, .176).rg - .5;
            uv += .046 * warp + .012 * (WeatherMap(uv, .043).rg - .5);
            float4 gravel = WeatherMap(uv, .124);
            float fleck = Billow(p * 156) - .5;
            float fines = 1 - smoothstep(.002, .011, footprint);
            gravel.b = .57 * gravel.b + .27 * WeatherMap(uv.yx, .048).b + .16 * gravel.g;
            float center = p.x - .18 * sin(p.z * .54) - .1 * sin(p.z * .13);
            float edge = abs(center) + .33 * (gravel.r - .5);
            float trail = (1 - smoothstep(.48, 1.08, edge)) * (1 - smoothstep(17, 32, p.z));
            float close = (1 - smoothstep(.017, .094, footprint)) * (1 - smoothstep(73, 85, abs(p.z)));
            close *= 1 - smoothstep(2.7, 5, abs(p.x));
            float pebble = smoothstep(.71, .87, gravel.b + .19 * (gravel.g - .5));
            float rim = smoothstep(.57, .69, gravel.b) - smoothstep(.68, .80, gravel.b);
            float3 loam = lerp(float3(.092, .062, .039), float3(.48, .31, .164), gravel.g);
            albedo = lerp(albedo, loam, .41 * close * trail);
            albedo *= 1 + close * (.81 * (gravel.r - .5) - .12 * rim + .29 * pebble + .58 * fleck * fines);
            float2 grad = float2(WeatherMap(uv + float2(.009, 0), .124).b,
                                 WeatherMap(uv + float2(0, .009), .124).b) - WeatherMap(uv, .124).b;
            bump.xz -= (grad * (.49 + 1.36 * pebble) + warp * .16) * close;
        }
    }
    n = normalize(n + bump - n * dot(bump, n));
}

// Directional sky occlusion at the scale of the object. Use fixed directions
// rather than screen-space samples so contacts survive camera motion.
float LocalSky(float3 pos,float3 n,float depth,uint m)
{
    float range=m>=6?52:(m==4||m==5?.72:4.8);
    float weight=1-smoothstep(.6,1.,depth/(m>=6?680:68));
    if(weight<=0)return 1;
    float bias=max(.003,depth*.00006);
    float occlusion=0;
    [unroll] for(int i=0;i<2;++i){
        float3 axis=i==0?float3(.69,.65,-.32):float3(-.51,.76,.39);
        axis=normalize(axis+n*(.42+max(0,-dot(axis,n))));
        RayDesc ray={pos+n*bias,bias,axis,range};
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(Scene,0,255,ray);
        while(q.Proceed()){
            if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
                q.CommitNonOpaqueTriangleHit();
        }
        if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT)
            occlusion+=1-smoothstep(0,range,q.CommittedRayT());
    }
    return 1-weight*.285*occlusion;
}

// q.y runs outwards from the roundabout at either end of the boulevard.
// A two-lane loop around the cottages rejoins an existing grid street.
// Project the entire junction onto the terrain so the verge never floats.
void Approach(float2 q,float radius,float pixel,float wear,inout float3 albedo)
{
    float width=lerp(20.5,9,smoothstep(-140,-42,q.y));
    float radial=length(q);
    float circle=abs(radial-28)-7;
    float approach=max(abs(q.x)-width,q.y+28);
    float arc=abs(length(float2(q.x+radius,max(q.y,0)))-radius);
    if(q.x>-radius) arc=max(arc,28-q.y);
    float link=length(q-float2(clamp(q.x,-2*radius,-28),0));
    float local=min(arc,link)-4.1;
    float run=min(min(circle,approach),local);
    float blend=1-smoothstep(2,6,pixel);
    float ring=1-smoothstep(16-pixel,16+pixel,radial);
    float3 lawn=lerp(float3(.037,.079,.019),float3(.115,.18,.056),wear);
    albedo=lerp(albedo,lawn,ring*blend);
    if(run>3+pixel) return;

    float3 asphalt=lerp(float3(.036,.042,.05),float3(.074,.078,.075),smoothstep(-10,36,q.y));
    asphalt*=.82+.35*wear;
    float median=1-smoothstep(2-pixel,2+pixel,abs(q.x));
    float dash=1-smoothstep(2.5-pixel,2.5+pixel,abs(frac(q.y/10)*10-5));
    float dividing=abs(abs(q.x)-width*(11./20.5));
    float stripe=(1-smoothstep(.095,.095+pixel,dividing))*dash*smoothstep(10,16,width);
    float rim=1-smoothstep(.09,.09+pixel,abs(run+.46));
    asphalt+=float3(.84,.64,.29)*(stripe+.73*rim)*saturate(.18/pixel);
    asphalt=lerp(asphalt,lawn,median*(1-smoothstep(-65,-36,q.y)));
    float verge=1-smoothstep(1.7-pixel,1.7+pixel,run);
    float lane=1-smoothstep(-pixel,pixel,run);
    albedo=lerp(albedo,float3(.32,.29,.225)*(.77+.42*wear),verge*blend);
    albedo=lerp(albedo,asphalt,lane*blend);
}

// The downtown street centres run between 59 m building lots. Filter
// markings individually so distant intersections remain stable on approach.
void StreetDetail(float3 p,float depth,inout float3 albedo)
{
    if(p.z < -4260 || p.z > -780 || p.x < -1650 || p.x > 1290 || p.y<7 || p.y>76)return;
    float pixel=clamp(depth*TanHalf/Resolution.y,.035,6);
    float2 block=(p.xz-3)/59;
    float2 road=abs(frac(block)-.5)*59;
    float across=min(road.x,road.y),along=max(road.x,road.y);
    float lane=1-smoothstep(4.3-pixel,4.3+pixel,across);
    float kerb=1-smoothstep(6.3-pixel,6.3+pixel,across);
    float wear=Noise(p*.23);
    float3 asphalt=float3(.034,.041,.048)*(.65+.55*wear);
    float intersections=smoothstep(5,7,along);
    float stripe=(1-smoothstep(.085,.085+pixel,across))*saturate(.14/pixel);
    float zebra=(1-smoothstep(.8,1.3,abs(along-6.7)))*smoothstep(.23,.34,abs(frac(across)-.5));
    asphalt+=float3(.68,.48,.23)*stripe*intersections+.48*zebra*(1-smoothstep(.12,.55,pixel));
    float lot=.5+.5*GroveNoise(floor(block+.5));
    float3 plaza=lot<.18?float3(.046,.094,.035)*(.66+.71*wear):albedo;
    float3 sidewalk=lerp(plaza,float3(.23,.225,.21)*(.79+.38*wear),kerb);
    float edge=smoothstep(0,285,CityEdge(p.xz));
    edge*=smoothstep(8,19,p.y)*(1-smoothstep(55,71,p.y));
    float side=p.z>-2500?1:-1;
    float2 q=float2(side*p.x,abs(p.z+2500)-1490);
    float radius=side>0?160.75:222.75;
    // Stop the grid at the cross street below the loop, clear of the island.
    if(q.x>-2*radius-35 && q.x<55)
        edge*=1-smoothstep(-91,-48,q.y);
    float2 curb=frac(p.xz/1.85);
    float grout=1-smoothstep(.01,.035,min(curb.x,curb.y));
    sidewalk*=1-.17*grout*(1-smoothstep(.12,.54,pixel));
    albedo=lerp(albedo,lerp(sidewalk,asphalt,lane),edge*(1-smoothstep(2,6,pixel)));
    if(q.y>=-320 && q.x>-2*radius-45 && q.x<45)
        Approach(q,radius,pixel,wear,albedo);
}

float3 PortSurface(float3 pos,float3 p,float3 d,float3 n,float3 l,uint m,
                   float depth,float3 body,uint tint,float vis,float occlusion)
{
    float footprint=depth*TanHalf*2/Resolution.y;
    float3 bounce=reflect(d,n);
    float facing=pow(1-saturate(-dot(d,n)),4);
    float detail=1-smoothstep(.7,3.7,footprint);
    bool wall=abs(n.y)<.35 && p.y>36 && m!=9;
    // Keep a consistent module along chamfered corners. The packed
    // material colour stays constant over all triangles of each facade.
    float style=Hash(float3(tint&255u,(tint>>8)&255u,(tint>>16)&255u));
    float2 tangent=float2(n.z,-n.x);
    float2 plane=float2(dot(p.xz,tangent),p.y-32);
    float width=m==6?lerp(2.76,3.61,style):lerp(1.53,2.68,style);
    float2 grid=plane/float2(width,3.6);
    float2 st=frac(grid)-.5;
    float2 cell=floor(grid);
    float facade=floor(dot(p,n)*3+.5);
    float room=Hash(float3(cell,facade));
    float floorStyle=Hash(float3(cell.y,facade,9));
    float2 halfSize=m==6?float2(.24+.136*style,.33):float2(.462,.35+.10*style);
    float vertical=step(.65,style);
    float mechanical=1-smoothstep(.33,.5,abs(frac((cell.y+floor(style*8))/14)-.5)*14);
    float sunShade=1-smoothstep(.06,.22,abs(st.y+.39));
    float bay=step(.5,frac((cell.x+.5)/4));
    float2 aa=clamp(footprint/float2(3.1,4.6),.008,.32);
    float2 edge=1-smoothstep(halfSize-aa,halfSize+aa,abs(st));
    float glass=wall?lerp(m==6?.23:.78,edge.x*edge.y,detail):0;
    float grunge=Billow(p*.123);
    body*=.85+.26*grunge;
    if(!wall){
        // Zinc seams, patched tar and scuppers on flat roofs.
        float2 seam=abs(frac(p.xz/float2(2.7,5.3))-.5);
        float joint=smoothstep(.44,.495,max(seam.x,seam.y));
        if(n.y>.8 && p.y>36){
            float grit=Billow(p*2.23)-.5;
            float roofAge=Billow(p*.27);
            body*=.72+.25*roofAge+detail*(.16*grit-.21*joint);
            if(tint==0x303641u){
                float slat=smoothstep(.5,.65,frac(p.x*3.2));
                body*=lerp(1,.42+slat*.98,1-smoothstep(.05,.31,footprint));
            }
            else if(m==9){
                // Standing seams on metal roofs and flush photovoltaic arrays.
                float2 module=abs(frac(p.xz/float2(1.19,2.17))-.5);
                float seal=smoothstep(.42,.49,max(module.x,module.y));
                float arrayMask=smoothstep(.34,.48,style)*smoothstep(.3,.52,roofAge);
                body=lerp(body,body*float3(.12,.195,.29),arrayMask*(1-.68*seal*detail));
            }
        }
        if(m!=9)return body;
    }
    float3 sky=SkyReflection(float3(bounce.x,abs(bounce.y),bounce.z));
    float3 exterior=lerp(float3(.049,.058,.065),sky,smoothstep(-.32,.3,bounce.y));
    if(glass>.015 && depth<780){
        float bias=max(.025,depth*.0002);
        RayDesc r={pos+n*bias,bias,bounce,2600};
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> reflected;
        reflected.TraceRayInline(Scene,0,255,r);
        while(reflected.Proceed()){
            if(Keep(reflected.CandidatePrimitiveIndex(),reflected.CandidateTriangleBarycentrics()))
                reflected.CommitNonOpaqueTriangleHit();
        }
        if(reflected.CommittedStatus()==COMMITTED_TRIANGLE_HIT){
            Vertex v=Mesh[3*reflected.CommittedPrimitiveIndex()];
            float3 nearby=Pigment(v.tint)*(.39+1.5*saturate(dot(v.n,l)));
            exterior=lerp(exterior,nearby,(1-smoothstep(460,780,depth))*exp(-.00055*reflected.CommittedRayT()));
        }
    }
    float glint=vis*pow(saturate(dot(bounce,l)),m==9?72:370);
    if(m==9)return lerp(body,exterior*occlusion,.10+.26*facing)+float3(1,.82,.57)*glint*.86;
    // Project each window onto a recessed blind or a dark room. The glazing
    // reflects the actual facing tower independently of the interior.
    float recess=dot(d.xz,tangent)*.38/max(.26,abs(dot(d,n)));
    float parallax=st.y+d.y*.24/max(.26,abs(dot(d,n)));
    float blind=smoothstep(-.04,.04,parallax+.9*room-.64);
    float curtain=1-smoothstep(.08,.15,abs(st.x+recess-.27));
    float topLight=smoothstep(.18,.28,parallax)*(1-smoothstep(.34,.45,parallax));
    float reveal=smoothstep(.31,.46,abs(st.x+recess));
    float light=room>.93 && floorStyle>.41?1:0;
    float3 interior=lerp(float3(.011,.024,.036),float3(.19,.164,.13),blind);
    interior*=1-.76*reveal;
    interior+=float3(.057,.045,.032)*curtain*step(.65,room);
    interior+=float3(.45,.42,.33)*topLight*step(.63,room);
    interior+=float3(.76,.46,.21)*(m==8?1.6:light)*(.46+.54*blind);
    interior=lerp(float3(.062,.068,.072),interior,detail);
    float3 coating=lerp(float3(.57,.78,.88),float3(.94,.82,.665),smoothstep(.56,.96,style));
    float3 pane=lerp(interior,exterior*coating,.38+.52*facing);
    pane*=1+detail*(.14*(floorStyle-.5)-.085*bay);
    pane=lerp(pane,body*.34,.77*mechanical*detail);
    pane+=float3(1,.8,.5)*glint*8;
    float rim=smoothstep(.26,.43,st.y)*detail;
    float3 spandrel=m==7?body*lerp(.34,.91,style):body;
    float fin=smoothstep(.375,.48,abs(st.x));
    spandrel*=1+detail*(.58*vertical*fin-.24*sunShade);
    spandrel+=float3(.17,.144,.092)*vis*detail*fin*vertical;
    return lerp(spandrel*(1-.27*rim),pane,glass);
}

float3 Shade(float3 d,float3 pos,uint k,float2 uv,float distanceToHit)
{
    Vertex a=Mesh[k],b=Mesh[k+1],c=Mesh[k+2];
    float3 w=float3(1-uv.x-uv.y,uv);
    float3 albedo=Pigment(a.tint)*w.x+Pigment(b.tint)*w.y+Pigment(c.tint)*w.z;
    uint m=a.material;
    float3 p=pos+Eye;
    float3 normal=a.n*w.x+b.n*w.y+c.n*w.z;
    float3 n=normal*rsqrt(max(dot(normal,normal),1e-12));
    // The heightfield has a single exterior. At a grazing hit its interpolated
    // normal can point past the horizon even on a front-facing triangle.
    if(m!=0 && dot(n,d)>0)n=-n;
    float3 l=normalize(Sun);
    bool foliage=m>=3 && m<=5;
    float3 surfaceNormal=n;
    if(m<=2) GroundDetail(p,d,distanceToHit,m,albedo,n);
    if(m==0 && !(Flags&1))StreetDetail(p,distanceToHit,albedo);
    float cloud=CloudShadow(p);
    float vis=SunVisibility(pos,m==0?surfaceNormal:n,l,distanceToHit)*cloud;
    float sky=saturate(n.y*.5+.5);
    float diffuse=saturate(dot(n,l));
    float wrap=foliage?.25:0;
    float3 direct=float3(1,.82,.57)*(3.7*vis)*(diffuse+wrap);
    float3 ambient=lerp(float3(.115,.101,.079),float3(.38,.57,.93),sky)*(.54+.46*cloud);
    float occlusion=(Flags&64)?1:LocalSky(pos,n,distanceToHit,m);
    float3 radiance=albedo*(ambient*occlusion+direct);
    if(m==2)radiance+=albedo*float3(.29,.25,.18)*occlusion;
    if(foliage){
        float footprint=distanceToHit*TanHalf*2/Resolution.y;
        float detail=1-smoothstep(.017,.18,footprint);
        float veins=0;
        if(detail>0)veins=Noise(p*float3(13,6,13))-.5;
        float root=saturate(uv.y);
        float transmission=saturate(-dot(n,l))*.55+pow(saturate(dot(d,l)),5);
        float3 backlit=albedo*float3(2.33,1.92,.72)*transmission*vis;
        if(m==3){
            float crown=Noise(p*.83);
            float3 tips=lerp(float3(.64,.76,.82),float3(1.32,1.18,.84),crown);
            float structure=1+veins*detail*.94;
            float needleScale=1-smoothstep(.005,.052,footprint);
            float mottling=Billow(p*float3(18,32,18))-.5;
            structure*=1+needleScale*mottling*.74;
            radiance=(radiance+backlit*.65)*tips*structure;
            radiance+=albedo*(.20+occlusion*(.21+.31*crown));
        }else{
            float3 pigment=m==4?lerp(float3(.44,.43,.35),float3(1.23,1.14,.94),sqrt(root)):1;
            float ridge=1-smoothstep(.015,.16,abs(2*uv.x+uv.y-1));
            float sheen=pow(saturate(dot(reflect(d,n),l)),28)*vis;
            // Thin leaves collect diffuse sky on both sides, including in cast shadow.
            float3 scatter=albedo*float3(.35,.41,.30)*(.57+.43*occlusion);
            radiance=(radiance+backlit+scatter)*pigment*(1+detail*(veins*.49+ridge*.16));
            radiance+=float3(.21,.19,.105)*sheen*occlusion;
        }
    }
    if(m>=6)
        radiance=PortSurface(pos,p,d,n,l,m,distanceToHit,radiance,a.tint,vis,occlusion);
    return radiance;
}

float3 Flight(float3 d,float jitter,out float depth)
{
    float seaT=d.y<-.00001?-Eye.y/d.y:1e8;
    float3 seaPoint=Eye+d*seaT;
    if((Flags&32)||length(seaPoint.xz)>18500)seaT=1e8;
    RayDesc r={float3(0,0,0),.047,d,min(1e6,seaT)};
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(Scene,0,255,r);
    while(q.Proceed()){
        if(Keep(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    float3 color;
    // The square page domain reaches beyond the disk of local water.
    // Give submerged outer corners back to the spherical ocean.
    bool hit=q.CommittedStatus()==COMMITTED_TRIANGLE_HIT;
    if(hit && !(Flags&32))hit=Eye.y+d.y*q.CommittedRayT()>=-.02;
    if(hit){
        depth=q.CommittedRayT();
        color=Shade(d,d*depth,q.CommittedPrimitiveIndex()*3,q.CommittedTriangleBarycentrics(),depth);
    }else if(seaT<1e7){
        depth=seaT;
        color=Sea(d,seaPoint,depth);
    }else{
        color=Planet(d,depth);
    }
    return Atmosphere(d,depth,color,jitter);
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

        float depth;
        float3 col=Flight(d,frac(theta+.25*i),depth);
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
    float2 e=s.uv-.5;
    col*=(lerp(.71,.39,smoothstep(1800,9600,Eye.y))*Exposure)*(1-.54*dot(e,e));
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
