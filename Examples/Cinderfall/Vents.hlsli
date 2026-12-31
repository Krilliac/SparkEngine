// Sample only the visible chord through each fumarole. The broad atmosphere
// march would otherwise step over the narrow jet at the base of the plume.
float3 ventSteam(float3 ro,float3 rd,float depth,float t,float jitter,float3 col)
{
    static const float4 vents[5]={
        float4(-9.6,22.1,1.35,2.6),float4(14.8,13.7,1.19,4.4),
        float4(3.8,17.3,.96,1.1),float4(-15.2,5.3,1.12,5.7),float4(18.6,1.4,1.18,3.3)
    };
    float lensq=max(dot(rd.xz,rd.xz),.0001);
    [loop] for(int k=0;k<5;++k){
        float4 vent=vents[k];
        float2 delta=vent.xy-ro.xz;
        float along=dot(delta,rd.xz)/lensq;
        float2 miss=delta-rd.xz*along;
        float radius=5.2*vent.z;
        float chord=(radius*radius-dot(miss,miss))/lensq;
        [branch] if(chord<=0.)continue;
        float start=max(0.,along-sqrt(chord));
        float endRay=min(depth,along+sqrt(chord));
        if(endRay<=start)continue;
        float wave=max(0.,cfAge(t)-basaltRange(vent.xy)/24.);
        float surge=smoothstep(0.,.18,wave)*exp(-.62*wave);
        float base=basaltHeight(vent.xy,t);
        float2 radial=normalize(vent.xy);
        float phase=t+vent.w;
        float rise=phase*1.48+3.8*(1.-exp(-wave*1.1));
        float optical=0.;
        float3 scatter=0.;
        int taps=shot.w>=2?12:8;
        float ds=(endRay-start)/taps;
        [loop] for(int j=0;j<taps;++j){
            float3 p=ro+rd*(start+ds*(j+jitter));
            float h=(p.y-base)/vent.z;
            if(h<0. || h>11.)continue;
            float loft=smoothstep(0.,3.,h);
            float2 wind=float2(.018*h*h,.086*h)+radial*loft*surge*1.9;
            float2 local=(p.xz-vent.xy)/vent.z-wind;
            float3 q=float3(local.x,h-rise,local.y);
            float twist=noise3(.81*q+vent.w);
            local+=loft*float2(1.95*(twist-.5),.38*sin(1.8*h-phase*2.1));
            float width=.24+.19*h+surge*.36;
            float profile=dot(local,local)/(width*width);
            if(profile>6.)continue;
            float3 flow=q*1.56+twist*1.8;
            float billows=noise3(flow)+.52*noise3(flow.zxy*2.17)+.24*noise3(flow*5.1);
            float jet=.55+.45*sin(phase*2.4-1.3*h);
            float vapor=lerp(.83+.34*jet,smoothstep(.55,1.17,billows),smoothstep(.0,1.65,h));
            float fade=1.-smoothstep(4.2+surge*3.,9.2+surge*2.,h);
            float tau=ds*exp(-profile)*vapor*fade*(1.32+surge*1.92)/(.53+.245*h);
            float3 light=float3(.39,.49,.58)*(.26+.66*twist+.32*loft);
            light+=float3(1.,.265,.055)*(1.1*exp(-.66*h)+.93*surge+.32*exp(-abs(cfAge(t)-.13)*5.));
            scatter+=exp(-optical)*(1.-exp(-tau))*light;
            optical+=tau;
        }
        col=scatter+exp(-optical)*col;
    }
    return col;
}
