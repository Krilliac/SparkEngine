// Tone-map only once. Reference white is 203 nits, scRGB 1.0 is 80 nits.
float3 DisplayColor(float3 c,float mode)
{
    c=max(c,0.);
    if(mode<.5)
    {
        c=saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));
        return pow(c,1./2.2);
    }
    float3 nits=1000.*c/(3.926108+c);
    if(mode>1.5) return nits/80.;
    float3 wide=mul(float3x3(.627404,.329283,.043313,
                             .069097,.91954,.011363,
                             .016391,.088013,.895596),nits);
    float3 y=pow(saturate(wide/10000.),2610./16384.);
    return pow((3424./4096.+2413./128.*y)/(1.+2392./128.*y),2523./32.);
}
