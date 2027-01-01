cbuffer Camera:register(b0){
 float3 Eye;float Time;
 float3 Forward;float Aspect;
 float3 Right;float TanHalf;
 float3 Up;float Day;
 float2 Resolution;uint Flags;uint Samples;
 float Weather;float Wind;float GI;float Lights;
 float Opening;float Drawer;float Solar;float Exposure;
}
struct Vertex{float3 p;uint material;float3 n;uint tint;};
StructuredBuffer<Vertex> Fixed:register(t0);
StructuredBuffer<Vertex> Moving:register(t1);
RaytracingAccelerationStructure Scene:register(t2);
StructuredBuffer<float4> Field:register(t3);
RWStructuredBuffer<float4> Probes:register(u0);
#include "Finishes.hlsli"
static const float PI=3.14159265;
float3 SunDir(){return normalize(float3(.54-.42*Solar,.81-1.02*Solar,1));}
float3 SunEnergy(){
 float e=SunDir().y;
 return lerp(float3(4.7,1.66,.54),float3(5.3,4.73,3.86),smoothstep(.006,.4,e))*smoothstep(-.055,.08,e)*(1-.85*Weather);
}
float3 Zenith(){return lerp(float3(.013,.027,.076),float3(.36,.64,1.02),Day)*lerp(1,.7,Weather);}
float3 Sky(float3 d){
 float3 sun=SunDir();
 float cosA=saturate(dot(d,sun));
 float dusk=1-smoothstep(.01,.26,abs(sun.y));
 float3 rim=lerp(float3(.03,.051,.106),float3(.92,1.22,1.54),Day);
 rim=lerp(rim,float3(1.72,.54,.21),dusk*(.4+.57*cosA));
 float3 sky=lerp(rim,Zenith(),smoothstep(0,.44,max(0,d.y)));
 sky+=float3(1,.66,.31)*(.1+.9*Day)*(pow(cosA,32)*.7+pow(cosA,950)*1.2+smoothstep(.99992,.99997,cosA)*14);
 return sky;
}
float3 Coast(float3 o,float3 d){
 float3 c=Sky(d);
 float2 uv=d.xz/max(.03,d.y+.095);
 float2 q=uv*.56+Time*.004;
 float clouds=FxNoise(q)+.47*FxNoise(q*2.1)+.24*FxNoise(q*5);
 c=lerp(c,lerp(float3(.064,.084,.144),float3(1.48,1.33,1.17),Day),smoothstep(1.04-.4*Weather,1.43,clouds)*smoothstep(.0,.15,d.y)*.68);
 float az=atan2(d.x,d.z);
 float shore=-.013+(smoothstep(.12,.54,abs(az))*.17+.012)*(.49+.38*sin(7*az)+.27*FxNoise(float2(az*35,17))+.10*FxNoise(float2(az*143,8)));
 if(d.y<shore) c=lerp(float3(.018,.025,.04),float3(.22,.32,.38),Day)*(.75+.3*FxNoise(d.xy*180));
 if(d.y<-.016){
  float t=-(o.y+12)/d.y;
  float2 p=o.xz+t*d.xz;
  float2 coord=p*float2(.12,.84);
  float r=FxNoise(coord+float2(Time*.17,Time*.35));
  float3 n=normalize(float3(.043*(FxNoise(coord*.28-Time*.25)-.5),1,.19*(r-.5)));
  float3 refl=reflect(d,n);
  c=lerp(float3(.002,.012,.021),float3(.024,.24,.29),Day)*(.56+.52*r)+Sky(refl)*(.05+.29*pow(1-abs(d.y),8));
  c+=SunEnergy()*pow(saturate(dot(refl,SunDir())),360)*1.85;
  c=lerp(c,Sky(d),.38*exp(-abs(d.y)*15));
 }
 return c;
}
Vertex Fetch(uint instance,uint i){
 if(instance==0)return Fixed[i];
 return Moving[i];
}
struct Hit{float t;float3 n;uint id;float3 tint;uint instance;};
float3 FinishPosition(Hit h,float3 p){
 // Moving BLAS contains the island drawer, sliding glazing and deforming sheers.
 if(h.instance==1){
  if(p.z<.2)p.z-=Drawer*.46;
  else if(h.id!=9)p.x-=sign(p.x)*Opening*3.935;
 }
 return p;
}
Hit Cast(float3 o,float3 d,float limit,bool indirect){
 RayDesc r;r.Origin=o;r.Direction=d;r.TMin=.0015;r.TMax=limit;
 RayQuery<RAY_FLAG_NONE> ray;
 ray.TraceRayInline(Scene,RAY_FLAG_NONE,255,r);
 while(ray.Proceed()){
  uint id=Fetch(ray.CandidateInstanceID(),3*ray.CandidatePrimitiveIndex()).material;
  if((id==8||id==19)&&(indirect||(Flags&128)))continue;
  ray.CommitNonOpaqueTriangleHit();
 }
 Hit h=(Hit)0;h.t=limit;h.id=99;
 if(ray.CommittedStatus()==COMMITTED_TRIANGLE_HIT){
  uint i=3*ray.CommittedPrimitiveIndex(),m=ray.CommittedInstanceID();
  Vertex a=Fetch(m,i),b=Fetch(m,i+1),c=Fetch(m,i+2);
  float2 uv=ray.CommittedTriangleBarycentrics();
  float3 n=a.n*(1-uv.x-uv.y)+b.n*uv.x+c.n*uv.y;
  if(dot(n,n)<.00001)n=cross(b.p-a.p,c.p-a.p);
  h.n=normalize(n)*((dot(n,d)>0)?-1:1);
  h.t=ray.CommittedRayT();h.id=a.material;h.instance=m;
  h.tint=pow(float3(a.tint>>16&255,a.tint>>8&255,a.tint&255)/255.,2.2);
 }
 return h;
}
float Visibility(float3 p,float3 d,float t){
 if(Flags&2)return 1;
 RayDesc r;r.Origin=p;r.Direction=d;r.TMin=.003;r.TMax=t;
 RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
 q.TraceRayInline(Scene,RAY_FLAG_NONE,255,r);
 float thru=1;
 while(q.Proceed()){
  uint mat=Fetch(q.CandidateInstanceID(),3*q.CandidatePrimitiveIndex()).material;
  if(mat==8||mat==19){if(!(Flags&128))thru*=mat==8?.94:.53;continue;}
  if(mat==9){thru*=.59;continue;}
  if(mat==10)continue;
  q.CommitNonOpaqueTriangleHit();
 }
 return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?0:thru;
}
float3 Bulb(int k){
 if(k==0)return float3(-5.14,2.42,-.18);
 if(k==1)return float3(4,2.05,-1.2);
 if(k==2)return float3(3.88,1.6,-5.18);
 if(k==3)return float3(-3.92,3.3,-4.4);
 if(k==4)return float3(0,3.36,3.33);
 return float3(0,2,6.5);
}
float3 Luminaire(float3 p,float3 n,int k,float3 shift){
 float3 delta=Bulb(k)+shift-p;
 float t=max(.001,length(delta));
 float3 l=delta/t;
 float strength=saturate(dot(n,l))*(k==1?5.4:k==0?4.2:k==5?1.6:2.9)/(.8+t*t);
 if(strength>.002&&t>.22)strength*=Visibility(p,l,t-.2);
 return float3(1,.577,.29)*strength;
}
static const uint3 Size=uint3(32,8,40);
static const float3 Cell=float3(.5,.5,.5);
static const float3 Corner=float3(-8,0,-6);
uint ProbeIndex(uint3 c){return (c.x+32*(c.y+8*c.z))*4;}
groupshared float4 gather[64];
[numthreads(64,1,1)]
void ProbeCS(uint3 block:SV_GroupID,uint lane:SV_GroupIndex){
 float3 o=Corner+(block+.5)*Cell;
 float y=(lane+.5)/32-1;
 float phi=2.39996323*lane;
 float3 d=float3(cos(phi)*sqrt(1-y*y),y,sin(phi)*sqrt(1-y*y));
 Hit h=Cast(o,d,15,true);
 float3 radiance;
 if(h.id==99)radiance=Sky(d)*.55;
 else{
  float3 p=o+h.t*d+h.n*.004;
  Surface s=Finish(h.id,FinishPosition(h,p),h.n,h.tint,.05);
  float3 light=Zenith()*.125;
  float3 sun=SunDir();float nd=saturate(dot(h.n,sun));
  if(nd>0)light+=nd*SunEnergy()*Visibility(p,sun,35);
  if(Lights>0)light+=6*Lights*Luminaire(p,h.n,lane%6,0);
  radiance=s.albedo*light*.58+s.emission*Lights;
  if(h.id==9)radiance+=Sky(d)*.23;
 }
 gather[lane]=float4(min(radiance,5),min(h.t,3));
 GroupMemoryBarrierWithGroupSync();
 if(lane==0){
  float3 avg=0,mx=0,my=0,mz=0;float room=0;
  [loop]for(int k=0;k<64;k++){
   float a=(k+.5)/32-1,theta=2.39996323*k;
   float3 v=gather[k].rgb;
   avg+=v;mx+=v*(sqrt(1-a*a)*cos(theta));my+=v*a;mz+=v*(sqrt(1-a*a)*sin(theta));room+=gather[k].w;
  }
  uint index=ProbeIndex(block);
  Probes[index]=float4(avg,room)/64;
  Probes[index+1]=float4(mx/64,0);Probes[index+2]=float4(my/64,0);Probes[index+3]=float4(mz/64,0);
 }
}
float3 Indirect(float3 p,float3 n){
 if(GI==0)return 0;
 float3 q=(p+.13*n-Corner)/Cell-.5;
 float3 f=frac(q);int3 lo=int3(floor(q));
 float3 sum=0;float w=0;
 [unroll]for(uint k=0;k<8;k++){
  int3 off=int3(k&1,(k>>1)&1,k>>2);
  float3 u=1-abs(f-off);uint idx=ProbeIndex(clamp(lo+off,0,int3(31,7,39)));
  float4 a=Field[idx];
  float weight=u.x*u.y*u.z*saturate(.59+dot(n,off-f)*.42)*clamp(a.w,.15,1);
  float3 incoming=a.rgb+1.55*(n.x*Field[idx+1].rgb+n.y*Field[idx+2].rgb+n.z*Field[idx+3].rgb);
  sum+=max(0,incoming)*weight;w+=weight;
 }
 if(Flags&256)sum=dot(sum,float3(.2126,.7152,.0722));
 return GI*sum/max(.012,w);
}

float3 Glint(float3 n,float3 d,float3 l,float rough,float3 f0){
 float3 h=normalize(l-d);
 float nh=saturate(dot(n,h)),nv=max(.018,dot(n,-d)),nl=saturate(dot(n,l));
 float a=max(.0016,rough*rough);float q=nh*nh*(a*a-1)+1;
 float D=a*a/(PI*q*q);
 float k=(rough+1)*(rough+1)/8;
 float3 F=f0+(1-f0)*pow(1-saturate(dot(-d,h)),5);
 return F*min(12,D*nl/(4*lerp(nv,1,k)*lerp(nl,1,k)));
}
float3 Shade(Hit h,float3 p,float3 d,float2 xi,bool secondary){
 Surface s=Finish(h.id,FinishPosition(h,p),h.n,h.tint,h.t*TanHalf*2/Resolution.y);
 float3 n=s.n;
 float3 o=p+h.n*.004;
 float3 sun=normalize(SunDir()+float3(xi.x,xi.y,0)*.023);
 float3 power=SunEnergy();
 float3 F=lerp(.038,s.albedo,s.metal);
 float3 diffuse=s.albedo*(1-s.metal);
 float3 rgb=diffuse*(Zenith()*.092+Indirect(p,h.n)*.85);
 float ndl=dot(n,sun);
 if((ndl>0||h.id==9)&&power.x>.001){
  float shadow=Visibility(o,sun,38);
  float transmission=h.id==9?.41*abs(ndl):0;
  rgb+=shadow*power*((max(0,ndl)+transmission)*diffuse*.6+Glint(n,d,sun,s.rough,F));
 }
 if(Lights>0){
  float3 local=0;
  [loop]for(int k=0;k<6;k++){
   float3 delta=Bulb(k)-p;
   if(dot(n,delta)>-.25){
    float3 beam=Luminaire(o,n,k,float3(xi.x,k==1?.03*xi.x:0,xi.y)*(k==1?.92:.24));
    local+=beam*(diffuse+Glint(n,d,normalize(delta),max(.23,s.rough),F)*.83);
   }
  }
  rgb+=Lights*(local+s.emission);
 }
 if(h.id==10)rgb+=s.emission*.028;
 if(h.id==15||p.y<-.1){
  float2 wave=p.xz+float2(.16,.11)*Time;
  float focus=1-abs(2*FxNoise(wave*4+FxNoise(wave*3-Time*.3))-1);
  rgb*=float3(.18,.68,.73)*(.74+pow(focus,7)*.67);
  rgb+=float3(.007,.21,.28)*Lights*(.53+focus*.6);
 }
 return rgb;
}
float3 Secondary(float3 o,float3 d,float2 xi){
 Hit other=Cast(o,d,110,true);
 if(other.id==99)return Coast(o,d);
 float3 p=o+d*other.t;
 return Shade(other,p,d,xi,true);
}
float3 TraceView(float3 d,float2 xi){
 float3 o=Eye;
 float3 sum=0,thru=1;
 [loop]for(int stepIndex=0;stepIndex<6;stepIndex++){
  Hit h=Cast(o,d,110,false);
  float t=(-.08-o.y)/min(-.00001,d.y);
  float3 wave=o+d*t;
  if(!(Flags&32)&&d.y<0&&t>.001&&t<h.t&&abs(wave.x)<6&&wave.z>8&&wave.z<17){
   float2 q=wave.xz;
   float r=FxNoise(q*float2(2,7)+Time*.39);
   float a=.064*sin(dot(q,float2(2.7,8.4))+Time*1.8+4*r)+.065*(FxNoise(q*13-Time*.59)-.5);
   float b=.044*sin(dot(q,float2(-4,7.1))-Time*1.52+5*r)+.051*(FxNoise(q*8+Time*.5)-.5);
   float3 n=normalize(float3(b*Wind,1,a*Wind));
   float3 reflected=reflect(d,n);reflected.y=abs(reflected.y);
   float3 under=refract(d,n,.751);
   float3 pool=Secondary(wave-float3(0,.004,0),under,xi);
   float3 sky=Flags&4?0:Secondary(wave+float3(0,.005,0),reflected,xi);
   float glimmer=pow(saturate(dot(reflected,SunDir())),540);
   float3 water=lerp(pool*.68+float3(.002,.055,.067)*Day,sky,.03+.95*pow(1-saturate(-dot(n,d)),4.6));
   return sum+thru*(water+SunEnergy()*glimmer*1.36);
  }
  if(h.id==99)return sum+thru*Coast(o,d);
  float3 p=o+h.t*d;
  if(h.id==8||h.id==19||h.id==9){
   Surface s=Finish(h.id,FinishPosition(h,p),h.n,h.tint,h.t/Resolution.y);
   float f=.046+.93*pow(1-saturate(-dot(h.n,d)),5);
   if(h.id==9){
    sum+=thru*(1-s.transmission)*Shade(h,p,d,xi,false);
    thru*=s.transmission;
   }else{
    if(!(Flags&4))sum+=thru*f*Secondary(p+h.n*.003,reflect(d,h.n),xi);
    thru*=s.transmission*float3(.966,.994,.988)*(1-f);
   }
   o=p+d*.004;
   continue;
  }
  float3 color=Shade(h,p,d,xi,false);
  Surface s=Finish(h.id,FinishPosition(h,p),h.n,h.tint,h.t/Resolution.y);
  if(!(Flags&4)&&s.rough<.76&&h.id!=10){
   float3 n=normalize(s.n+.074*s.rough*float3(xi.x,xi.y,xi.x*xi.y));
   float3 rd=reflect(d,n);
   if(dot(rd,h.n)<0)rd=reflect(d,h.n);
   float3 f0=lerp(.046,s.albedo,s.metal);
   float3 f=(f0+(1-f0)*pow(1-saturate(dot(-d,n)),5))*(1-smoothstep(.23,.76,s.rough));
   float3 env=Secondary(p+h.n*.005,rd,xi);
   color=color*(1-f*.72)+env*f;
  }
  return sum+thru*color;
 }
 return sum;
}
struct Screen{float4 pos:SV_Position;float2 uv:TEXCOORD0;};
Screen VS(uint i:SV_VertexID){
 Screen s;s.uv=float2((i<<1)&2,i&2);s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);return s;
}
float4 BeautyPS(Screen s):SV_Target{
 float3 c=0;
 float angle=FxHash(floor(s.pos.xy))*6.28318;
 [loop]for(uint sampleID=0;sampleID<Samples;sampleID++){
  float2 offset=Samples==1?0:float2(sampleID==0?-.375:sampleID==1?.125:sampleID==2?.375:-.125,
                                    sampleID==0?-.125:sampleID==1?-.375:sampleID==2?.125:.375);
  float2 q=(s.uv+offset/Resolution)*2-1;
  float3 d=normalize(Forward+TanHalf*(q.x*Aspect*Right-q.y*Up));
  float theta=angle+sampleID*1.57079633;
  c+=max(0,TraceView(d,float2(cos(theta),sin(theta))));
 }
 c/=Samples;
 float inside=1-smoothstep(3,7,Eye.z);
 // Expose for the sea through the glazing, or for the interior on the reverse angle.
 float view=smoothstep(.22,.85,Forward.z);
 float daylight=lerp(lerp(.87,1.46,inside),.56,view);
 float gain=(Flags&16)?1:Exposure*lerp(lerp(1.62,2.45,inside),daylight,Day);
 c*=gain*(1-.15*dot(s.uv-.5,s.uv-.5));
 c=c*(2.51*c+.03)/(c*(2.43*c+.59)+.14);
 return float4(pow(saturate(c),1/2.2)+(FxHash(s.pos.xy)-.5)/255,1);
}
