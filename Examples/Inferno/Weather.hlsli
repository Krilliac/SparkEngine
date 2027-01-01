// The front arrives ahead of the downpour and lingers as the rain eases.
float CloudFront()
{
    return saturate(.38*smoothstep(27,36,Time)+.62*Rain());
}

float3 Sky(float3 d)
{
    float elevation=saturate(d.y);
    float3 sun=normalize(Sun);
    float angle=length(d-sun);
    float front=CloudFront();
    float horizon=exp(-4.3*elevation);
    float3 clearSky=lerp(float3(.078,.21,.39),float3(1.43,1.07,.69),horizon);

    // Two wind speeds separate the broken lower deck from the high veil.
    // Compress the projection near the horizon to limit subpixel detail.
    float2 plane=d.xz/(.21+elevation);
    float2 drift=float2(Time*Wind,.17*Time);
    float veil=Noise(float3(plane*1.47-drift*.018,4.3));
    float3 p=float3(plane*2.35-drift*.046,2.7);
    float mass=Noise(p);
    float folds=Noise(p*2.46+mass*1.3);
    float detail=Noise(p*5.9+folds*1.9);
    float density=.52*mass+.26*folds+.13*detail+.09*veil+.16*Weather+.26*front;
    float cover=smoothstep(.38,.68,density);
    float core=smoothstep(.49,.97,density);
    float3 cloud=lerp(float3(.96,.98,1.01),float3(.088,.126,.164),core);
    cloud*=.74+.46*veil;
    float3 sky=lerp(clearSky,cloud,cover);
    sky=lerp(sky,float3(.48,.60,.71),front*(.12+.54*horizon));

    // Keep the solar disc aligned with the light used by the DXR shadows.
    float edge=max(.00045,TanHalf/max(1,Resolution.y));
    float disc=1-smoothstep(.00465-edge,.00465+edge,angle);
    float rim=4*cover*(1-cover);
    float glow=exp(-3.6*angle)*(2.8+rim*1.5)+4*exp(-22*angle);
    float transmission=(1-front)*(1-.87*core);
    sky+=float3(1,.625,.278)*transmission*(glow+19*disc*(1-cover));
    return sky+Flash()*float3(.42,.75,1.5)*(.84+.32*veil);
}

float ValleyMist(float3 p)
{
    // Follow the broad valley walls, leaving the fine terrain relief visible.
    float ridge=smoothstep(38,84,max(abs(p.x),abs(p.z)));
    float floorY=.48*sin(p.x*.19+p.z*.13)+.36*cos(p.z*.43-p.x*.09)
                +ridge*(18+7*sin(p.x*.12+p.z*.06));
    float height=max(0,p.y-floorY);
    float wisp=Noise(float3((p.xz-float2(Time*Wind*.39,0))*.105,p.y*.29));
    return exp(-height*.23)*smoothstep(.18,.81,wisp);
}

// Interpolate three shadow rays on a world-aligned grid perpendicular to
// sunlight. The same probes serve neighbouring pixels as the camera moves.
float CanopyLight(float3 p,float3 sun)
{
    float3 side=normalize(float3(sun.z,0,-sun.x));
    float3 up=cross(sun,side);
    float2 f=frac(float2(dot(p,side),dot(p,up))/.85);
    float3 origin=p-.85*(side*f.x+up*f.y);
    float s=f.x+f.y;
    float3 corner=origin+(s>1?.85:0)*(side+up);
    float a=Visible(origin+.85*side,sun,80);
    float b=Visible(origin+.85*up,sun,80);
    float c=Visible(corner,sun,80);
    return a*min(f.x,1-f.y)+b*min(f.y,1-f.x)+c*abs(1-s);
}

float3 Atmosphere(float3 col,float3 d,float depth,float trans)
{
    float3 sun=normalize(Sun);
    float forward=saturate(dot(d,sun));
    float rain=Rain();
    float front=CloudFront();
    float mist=.43*ValleyMist(Eye+d*(.31*depth))+.57*ValleyMist(Eye+d*(.77*depth));
    float path=depth*smoothstep(0,13,depth);
    float tau=path*(.0048+.0065*rain+(.007+.024*front)*mist);
    float3 air=lerp(float3(.33,.405,.486),float3(.29,.411,.531),front);
    air+=float3(.52,.34,.15)*pow(forward,6)*(1-front);
    air+=Flash()*float3(.23,.36,.63);
    float3 result=lerp(col,air*(.21+.79*trans),1-exp(-tau));

    // Only trace the forward scattering lobe. Fade the fixed sample plane
    // in behind nearby objects, keeping fire emission in the later plume pass.
    float shaft=smoothstep(.68,.98,forward)*smoothstep(12,25,depth)*(1-front)*trans;
    if(shaft>.001 && !(Flags&64))
        result+=float3(.092,.055,.021)*shaft*CanopyLight(Eye+d*11.5,sun)*(.6+mist);
    return result;
}
