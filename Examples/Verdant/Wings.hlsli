// Blue morphos over the stream, then a flight of swifts above the trees.
struct Wing
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 coords : TEXCOORD1;
    nointerpolation uint kind : TEXCOORD2;
};
Wing WingVS(uint vertex : SV_VertexID, uint id : SV_InstanceID)
{
    float seed=Hash(float(id)+42);
    float angle=seed*6.283185;
    float side=vertex<6?-1:1;
    uint k=vertex%6;
    float2 uv=float2((k==1||k==2||k==4)?1:0,(k==2||k==4||k==5)?1:0);
    float3 p;
    float flap,size,heading;
    uint kind=id<55?0:(id<78?1:2);
    if(kind==0)
    {
        float z=-17+52*Hash(id+8.)+1.45*sin(Time*.93+angle);
        p=float3(Bank(z)+2.2*sin(Time*.87+id),1.44+.64*cos(1.96*Time+angle)+seed,z);
        heading=angle+sin(Time*.88+angle);
        flap=.12+1.15*sin(Time*(34+seed*16)+angle);
        size=.071*(1-.95*smoothstep(.18,.6,Storm));
    }
    else if(kind==1)
    {
        float a=(Time-13)*.295;
        p=float3(30*sin(a+seed*.68-1.1),28+seed*6+sin(a*2+id),32+9*Hash(id+5.)+6*cos(a+angle));
        flap=.19+.44*sin(16*Time+angle)*smoothstep(0,.6,sin(3*Time+id));
        heading=1.57-.45*sin(a);
        size=.43;
    }
    else
    {
        float z=Hash(id+31.)*68-19;
        p=float3(Bank(z)+8*seed-4,1+Hash(id+11.)*6,z)+.45*float3(sin(Time+id),sin(Time*1.69+id),cos(Time+id));
        flap=.35;
        heading=angle+Time*2;
        size=.013*(1-Storm);
    }
    float3 axis=float3(cos(heading),0,-sin(heading));
    float3 along=float3(sin(heading),0,cos(heading));
    float spread=uv.x*side;
    p+=size*(axis*(spread*cos(flap))+float3(0,uv.x*sin(flap),0)+along*((uv.y-.5)*(kind==1?.45:1.19)));
    Wing o;
    o.world=p;o.pos=Project(p);o.coords=uv;o.kind=kind;
    return o;
}
float4 WingPS(Wing i):SV_Target
{
    float x=i.coords.x,y=i.coords.y;
    float3 c;
    if(i.kind==1)
    {
        float b=.59+.15*sin(x*4)-.47*x*x;
        clip(.33*(1-x)+.025-abs(y-b));
        c=float3(.016,.025,.028);
    }
    else if(i.kind==0)
    {
        float a=length((i.coords-float2(.53,.70))*float2(2.24,3.4));
        float b=length((i.coords-float2(.39,.32))*float2(2.92,3.51));
        float d=min(a,b);
        if(x>.06)clip(1-d);
        float veins=abs(sin(atan2(y-.45,x+.04)*17));
        c=lerp(float3(.006,.01,.025),float3(.011,.21,.78),saturate((.85-d)*13)*smoothstep(.02,.14,x)*(.65+.35*veins));
        if(d>.84&&d<.935&&veins<.25)c=.95;
    }
    else c=float3(1.75,1.48,.57);
    if(i.kind!=2)c+=GIIntensity*Indirect(i.world,float3(0,1,0),normalize(Eye-i.world),c,.72);
    return float4(Haze(i.world,c),1);
}
