cbuffer View:register(b0){
 float3 Eye;float Time;
 float3 Forward;float Aspect;
 float3 Right;float TanHalf;
 float3 Up;uint Pass;
 float2 Resolution;uint Flags;uint MirrorPass;float RainScale;float Wind;float2 Reserved; // x is internal width / display width
}
struct Lot{float4 rect;float height,seed,roof,unused;};
struct Lamp{float3 p;float range;float3 c;float intensity;};
StructuredBuffer<Lot> Lots:register(t2);
RaytracingAccelerationStructure Buildings:register(t3);
StructuredBuffer<Lamp> Lamps:register(t4);
RWStructuredBuffer<Lamp> OutputLamps:register(u0);
RWStructuredBuffer<uint4> Draws:register(u1);
Texture2D<float4> Mirror:register(t10);
float Hash(float p)
{
    float3 h=frac(p*float3(.1031,.11369,.13787));
    h+=dot(h,h.yzx+19.19);
    return frac((h.x+h.y)*h.z);
}
float Hash2(float2 p)
{
    float3 q=frac(p.xyx*float3(.1031,.1030,.0973));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float Noise(float2 p)
{
    float2 i=floor(p),f=frac(p);
    f=f*f*(3-2*f);
    return lerp(lerp(Hash2(i),Hash2(i+float2(1,0)),f.x),
                lerp(Hash2(i+float2(0,1)),Hash2(i+1),f.x),f.y);
}
float3 Hero(float t){return float3(2.8+1.6*sin(.59*t),118*smoothstep(24,42,t),20*t);}
float4 Project(float3 p){
 float3 q=p-Eye;float z=dot(q,Forward);
 return float4(dot(q,Right)/(Aspect*TanHalf),dot(q,Up)/TanHalf,z-.06,z);
}
float3 Ray(float2 uv){
 float2 b=(uv*2-1)*float2(Aspect,-1)*TanHalf;
 return normalize(Forward+b.x*Right+b.y*Up);
}
float3 Fog(float3 p,float3 color){
 float d=length(p-Eye),h=smoothstep(10,125,p.y);
 float3 mist=lerp(float3(.065,.103,.18),float3(.125,.089,.2),h);
 return lerp(color,mist,1-exp(-d*lerp(.009,.004,h)));
}
#include "City.hlsli"
StructuredBuffer<uint4> VisibleIDs:register(t5);
#include "Motion.hlsli"
// Each of the first four groups also compacts one traffic class in stable ID order.
// Keep objects that overlap either the camera frustum or its water-plane reflection.
groupshared uint keep[128];
bool InFrustum(float3 p,float radius){
 float4 c=Project(p);
 return c.w>-radius && abs(c.x)<c.w+radius*(1+1/(Aspect*TanHalf)) &&
        abs(c.y)<c.w+radius*(1+1/TanHalf);
}
[numthreads(64,1,1)]
void GenerateCS(uint k:SV_DispatchThreadID){
 Lot l=Lots[k/16];uint local=k%16;
 float seed=l.seed+local*31;
 float r=Hash(seed);
 Lamp lamp;
 float side=sign(l.rect.x);
 float x=side<0?l.rect.z:l.rect.x;
 lamp.p=float3(x-side*.8,local<4?3.75:lerp(8,l.height,(local-4.0)/12),lerp(l.rect.y,l.rect.w,local<4?(local+.5)/4:r));
 lamp.range=local<4?13:18;
 lamp.c=r<.33?float3(.016,.62,1.1):r<.66?float3(1,.015,.25):float3(1,.29,.035);
 lamp.intensity=(3.5+1.3*sin(Time*1.9+seed))*(1+.5*sin(Time*.83+l.seed));
 OutputLamps[k]=lamp;
 uint group=k/64, lane=k%64;
 if(group<4){
  uint count=group==0?2:group==1?32:group==2?40:128;
  if((group==1||group==2)&&(Flags&2))count=0;
  if(group==3&&(Flags&4))count=0;
  [unroll]for(uint halfIndex=0;halfIndex<2;halfIndex++){
    uint id=lane+64*halfIndex;
    bool visible=false;
    if(id<count){
     float3 pos=group==3?PedestrianOrigin(id):TrafficOrigin(id,group==2);
     float radius=group==3?2.4:4.1;
     visible=group==0||InFrustum(pos,radius)||(!(Flags&8)&&InFrustum(pos*float3(1,-1,1),radius));
    }
    keep[id]=visible?1:0;
  }
  GroupMemoryBarrierWithGroupSync();
  if(lane==0){
   uint n=0;
   [loop]for(uint v=0;v<count;v++)if(keep[v]){Draws[4+group*128+n]=uint4(v,0,0,0);n++;}
   Draws[group]=uint4(group==0?24576:group==3?1152:2880,n,0,0);
  }
 }
}
float3 NdLight(float3 p,float3 n,uint index){
 float3 total=0;
 [loop]for(uint j=0;j<16;j++){
  Lamp a=Lamps[index*16+j];
  float3 d=a.p-p;
  float w=saturate(1-dot(d,d)/(a.range*a.range));
  total+=a.c*(a.intensity*w*w*saturate(dot(n,d)*rsqrt(.01+dot(d,d)))/(.85+.28*dot(d,d)));
 }
 return total;
}
float3 TraceCity(float3 origin,float3 dir,out float dist){
 RayDesc r;r.Origin=origin;r.Direction=dir;r.TMin=.012;r.TMax=378;
 RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
 q.TraceRayInline(Buildings,RAY_FLAG_NONE,255,r);
 while(q.Proceed()){}
 dist=600;
 if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT)return CitySky(dir);
 uint id=q.CommittedInstanceID();uint index=id/8,part=id%8;Lot l=Lots[index];
 dist=q.CommittedRayT();float3 p=origin+dir*dist;
 uint face=q.CommittedPrimitiveIndex()/2;
 float3 n=face==0?float3(0,0,-1):face==1?float3(0,0,1):face==2?float3(-1,0,0):face==3?float3(1,0,0):face==4?float3(0,-1,0):float3(0,1,0);
 float3 c=0;
 if(part==0)c=CityFacade(p,n,l.rect,l.height,l.seed,dir);
 else{
  float3 unit=q.CommittedObjectRayOrigin()+dist*q.CommittedObjectRayDirection();
  float3 neon=CityNeon(Hash(l.seed+11));
  float2 faceUV=float2(abs(n.x)>.5?unit.z:unit.x,unit.y);
  float2 bay=frac(faceUV*float2(11,6));
  c=float3(.021,.033,.052)*(1+n.y*.4);
  if(part==1||part==2){
   c+=neon*(.075+.36*step(.24,bay.y)*step(.2,bay.x)*step(.5,Hash2(floor(faceUV*float2(11,6))+l.seed)));
   c+=neon*2*step(.94,unit.y)*(1-abs(n.y));
  }
  if(part==4)c=float3(8,.016,.006)*(.14+.86*pow(.5+.5*cos(Time*4+l.seed),6));
  if(part==5)c+=neon*(n.y<-.5?.22:abs(n.x)*1.15);
  if(part==7)c+=float3(4.1,2.8,1.7)*saturate(.72-n.y);
 }

 if(!(Flags&16)) c+=NdLight(p,n,index)*(.135+min(c,.34));
 return lerp(Fog(p,c),CitySky(dir),smoothstep(318,378,max(dist,abs(p.z-Eye.z))));
}
// Signed-distance light sculpture suspended above intersections.
float3 NdHalo(float3 p,float k){
 float3 q=p;
 float a=k*.7+Time*.62;float2 rot=float2(cos(a),sin(a));
 q.xz=float2(dot(rot,p.xz),dot(float2(-rot.y,rot.x),p.xz));
 float d=length(q);
 float wings=abs(abs(q.x)-(.19+.49*sin(2.5*(q.y+.35))+.12*cos(q.y*11+Time)));
 float ring=abs(length(p.xy)-.95);
 float disk=1-smoothstep(.98,1.05,length(p.xy));
 float rays=pow(abs(sin(atan2(p.y,p.x)*18+.5*Time)),18);
 float glyph=exp(-32*wings)*smoothstep(-.75,-.23,q.y)*(1-smoothstep(.53,.7,q.y));
 float e=exp(-110*ring)+.58*exp(-15*ring)+disk*(.13+glyph*1.7+rays*smoothstep(.67,.95,d));
 return lerp(float3(.01,1.8,3.6),float3(3.7,.035,.64),Hash(k*3)) * e*(.65+.35*cos(p.y*172+Time*11));
}
float3 NdProjectors(float3 o,float3 rd,float stop){
 float3 emit=0;
 if(abs(rd.z)>.03){
  float dir=sign(rd.z);
  float first=floor((o.z-36)/72)+(rd.z>0?1:0);
  [unroll]for(int j=0;j<3;j++){
   float k=first+j*dir;
   float t=(36+k*72-o.z)/rd.z;
   float3 p=o+t*rd;
   float size=4.7;
   float h=k<7?12:86+20*sin(k*7);
   float3 q=(p-float3(6*sin(k*5),h,p.z))/size;
   if(t>.3&&t<stop&&dot(q,q)<1.22)
    emit+=NdHalo(q,k)*exp(-.012*t)*smoothstep(.4,6,t);
  }
 }
 return emit;
}
float3 NdPavement(float3 p,float3 rd,float2 uv){
 float3 base=CityRoad(p,rd);
 float2 q=p.xz;
 float ripple=Noise(q*float2(7,49)+Time*.47);
 float patch=Noise(q*.7)+.18*Noise(q*6.3);
 float wet=smoothstep(.29,.81,patch)*(.22+.78*RainScale);
 float2 slope=(float2(ripple,Noise(q*17.1-Time*.52))-.5)*lerp(.065,.006,wet)*lerp(1,.19,smoothstep(4,36,length(p-Eye)));
 float3 n=normalize(float3(slope.x,1,slope.y));
 float3 dir=reflect(rd,n);dir.y=max(.005,dir.y);
 float3 spec=0;
 if(!(Flags&8)){
  float rt;
  spec=TraceCity(p+.012*dir,dir,rt);
  if(!(Flags&64))spec+=NdProjectors(p,dir,rt);
  int2 at=clamp(int2((uv+slope*.19)*Resolution),0,int2(Resolution)-1);
  float4 traffic=Mirror.Load(int3(at,0));
  spec=lerp(spec,traffic.rgb,saturate(traffic.a));
 }
 if(!(Flags&16)){
  int row=int(floor(p.z/24)-floor(Eye.z/24))+16;
  if(row>=0 && row<33)base+=.16*NdLight(p,n,row*12+(p.x>0?1:0));
 }
 float3 car=Hero(Time);
 float2 delta=q-car.xz;
 float2 chase=q-float2(-2.8,car.z-9);
 float contact=exp(-car.y*.55);
 float shadow=exp(-dot(delta*float2(.83,.43),delta*float2(.83,.43)))+exp(-dot(chase*float2(.83,.43),chase*float2(.83,.43)));
 base*=1-.94*saturate(shadow*contact);
 base+=contact*(float3(.0,.4,.86)*exp(-length(delta*float2(1,.54))*1.55)+float3(.58,.015,1)*exp(-length(chase*float2(1,.54))*1.5));
 float tail=exp(-3*abs(abs(delta.x)-.76)-abs(delta.y+3)*.29)*smoothstep(2,3,-delta.y);
 base+=contact*(float3(1.85,.018,.004)*tail+float3(.24,.55,.69)*exp(-.24*abs(delta.y-5)-abs(delta.x)*.64)*smoothstep(1.9,3,delta.y));
 float fresnel=pow(1-saturate(-rd.y),4);
 return Fog(p,base+spec*(.09+.31*wet+.37*fresnel)*(.71+.39*ripple));
}
struct Screen {float4 pos:SV_Position;float2 uv:TEXCOORD0;};
Screen VS(uint i:SV_VertexID){
 Screen s;s.uv=float2((i<<1)&2,i&2);s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);return s;
}
struct Fragment{float4 color:SV_Target;float depth:SV_Depth;};
Fragment CityPS(Screen s){
 float3 rd=Ray(s.uv);float dist;
 float3 c=TraceCity(Eye,rd,dist);
 float y=-Eye.y/min(rd.y,-.00001);
 if(y<dist && y>0){
  dist=y;
  c=NdPavement(Eye+dist*rd,rd,s.uv);
 }
 if(!(Flags&64))c+=NdProjectors(Eye,rd,dist);
 Fragment o;
 o.color=float4(max(c,0),1);o.depth=saturate(1-.06/max(.061,dist*dot(rd,Forward)));return o;
}
Texture2D<float4> Beauty:register(t0);
Texture2D<float> DistanceZ:register(t1);
float3 ReadColor(int2 p){return Beauty.Load(int3(clamp(p,int2(0,0),int2(Resolution)-1),0)).rgb;}
float NdNoise(float3 p){
 float i=floor(p.y),f=frac(p.y);
 return lerp(Noise(p.xz+31.2*i),Noise(p.xz+31.2*(i+1)),f*f*(3-2*f));
}
float3 NdSteam(float3 rd,float stop,float2 pix,float3 color){
 float t=.2+Hash2(pix)*.45;
 float trans=1;float3 scatter=0;
 [loop]for(uint it=0;it<60 && t<min(84,stop);it++){
  float3 p=Eye+rd*t;
  float stride=clamp(.42+t*.027,.42,2.3);
  float h=p.y;
  if(h<13 && abs(p.x)<16){
   float side=sign(p.x);
   float id=round((p.z-side*5)/19);
   float k=Hash(id*17.3+side*7);
   float2 off=p.xz-float2(8.95*side,19*id+side*5);
   off+=float2(sin(1.3*Time+h*.7+k),-1.4)*h*.21*Wind;
   float radius=.54+h*.51;
   float edge=1-dot(off,off)/(radius*radius);
   if(edge>0){
    float3 q=p*float3(1.4,.68,1.4)-float3(.36*Wind,1.82,.24*Wind)*Time;
    float f=NdNoise(q)*.66+.34*NdNoise(q*2.25);
    float density=edge*smoothstep(.24,.81,f)*exp(-.24*h)*(.34+.24*sin(Time+k*32));
    float a=1-exp(-stride*density);
    scatter+=trans*a*lerp(float3(.22,.67,1.01),float3(1.15,.18,.46),k);
    trans*=1-a;
   }
  }
  t+=stride;
 }
 return color*trans+scatter;
}
float RainLayer(float2 uv,float layer,float z)
{
    float2 p=float2(uv.x*Aspect+(.12+.04*layer)*uv.y,uv.y)*float2(145,12)*layer;
    p.y+=Hash(floor(p.x))*21;
    p.y-=Time*(14+layer*4);
    float2 id=floor(p);
    float k=Hash2(id);
    float2 f=frac(p)-.5;
    float x=f.x+.34*sin(753*k);
    return smoothstep(.78,1,k)*saturate(1-abs(x)*6)*saturate(1-abs(f.y)*(2.1+5*Hash2(id+5)))
           *smoothstep(.3,3,z/layer);
}

float4 PostPS(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target{
 int2 px=int2(pos.xy)*int(Reserved.x);float3 rd=Ray(uv);
 // Conservative nearest-surface depth keeps steam behind subpixel silhouettes.
 float z=DistanceZ.Load(int3(px,0));
 if(Reserved.x>1){
  z=min(z,DistanceZ.Load(int3(px+int2(1,0),0)));
  z=min(z,DistanceZ.Load(int3(px+int2(0,1),0)));
  z=min(z,DistanceZ.Load(int3(px+1,0)));
 }
 float stop=.06/max(.00001,(1-z)*dot(rd,Forward));
 float3 c=ReadColor(px);
 if(Reserved.x>1){
  c=(c+ReadColor(px+int2(1,0))+ReadColor(px+int2(0,1))+ReadColor(px+1))*.25;
 }
 float3 blur=0;
 float3 local=0;
 [unroll]for(int i=0;i<8;i++){
  float2 d=float2(cos(i*.785398),sin(i*.785398));
  local+=ReadColor(px+round(d));
  [unroll]for(int j=0;j<4;j++){
   float2 r=d*float2(1.45,1)*exp2(1+j)*Resolution.y/650;
   blur+=min(7,max(0,ReadColor(px+round(r))-.44));
  }
 }
 float3 mean=local*.125;
 c=lerp(c,mean,.26*saturate(length(mean-c)*2));
 c+=blur*.013;
 [unroll]for(int a=-5;a<=5;a++){
  float3 light=ReadColor(px+int2(a*Resolution.y*.009,0));
  c+=min(8,max(0,light-1.7))*.019*exp(-abs(a)*.36)*float3(.44,.69,1);
 }
 if(!(Flags&32)&&Eye.y<65)c=NdSteam(rd,stop,px,c);
 float rain=RainScale*(RainLayer(uv,.83,stop)+RainLayer(uv,1.66,stop)+RainLayer(uv,2.5,stop))*(1-smoothstep(30,99,Eye.y));
 c+=rain*(.067+min(1.5,length(c))*.21)*float3(.68,.87,1);
 float2 v=uv*2-1;c*=.78*(1-.195*dot(v,v));
 c=max(0,c-.006);
 c=c*(2.51*c+.03)/(c*(2.43*c+.59)+.14);
 return float4(pow(saturate(c),.45454)+(Hash2(px)-.5)/255,1);
}
