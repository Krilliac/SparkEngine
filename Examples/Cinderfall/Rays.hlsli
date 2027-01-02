RaytracingAccelerationStructure shardScene : register(t4);

// The distance-field architecture retains its own shadow queries. Inline
// rays supply the missing occlusion and reflections from moving fragments.
float3 TraceLight(float3 p,float3 n,float3 v,float3 color,float t)
{
    if (t<16. || length(p.xz)>40.) return color;
    RayDesc ray;
    ray.Origin=p+.035*n;
    float3 lamp=float3(0,5,0)-ray.Origin;
    ray.TMin=.025;
    ray.TMax=length(lamp);
    ray.Direction=lamp/max(.001,ray.TMax);
    if (dot(ray.Direction,n)>0 && ray.TMax>.05)
    {
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> shadow;
        shadow.TraceRayInline(shardScene,RAY_FLAG_NONE,255,ray);
        while(shadow.Proceed()) {}
        if (shadow.CommittedStatus()==COMMITTED_TRIANGLE_HIT)
            color*=lerp(.85,.48,saturate(dot(ray.Direction,n)));
    }
    ray.Direction=reflect(-v,n);
    ray.TMax=26.;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> bounce;
    bounce.TraceRayInline(shardScene,RAY_FLAG_NONE,255,ray);
    while(bounce.Proceed()) {}
    if (bounce.CommittedStatus()==COMMITTED_TRIANGLE_HIT)
    {
        Shard s=bodies[bounce.CommittedInstanceID()];
        float weight=(.14+.62*pow(1.-saturate(dot(n,v)),4.))*exp(-bounce.CommittedRayT()*.068);
        float3 radiance=s.material<1.5 ? float3(1.,.47,.095)*(.7+s.heat*4.) :
                                          float3(.065,.041,.036)+float3(.45,.12,.018)*s.heat;
        color=lerp(color,radiance,weight);
    }
    return color;
}
