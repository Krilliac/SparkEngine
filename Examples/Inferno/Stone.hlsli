// The same trilinear value noise as Noise(), with its analytic gradient.
// Ray hits can straddle an edge, so screen-space derivatives are unsuitable.
float4 StoneRelief(float3 p)
{
    float3 cell = floor(p), f = frac(p);
    float3 w = f*f*(3-2*f), dw = 6*f*(1-f);
    float4 result = 0;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float3 corner = float3(i&1, (i>>1)&1, i>>2);
        float3 a = lerp(1-w, w, corner);
        float3 grad = (2*corner-1)*dw*a.yzx*a.zxy;
        result += Hash(cell+corner)*float4(grad, a.x*a.y*a.z);
    }
    return result;
}

float3 Stone(float3 p, inout float3 n, float3 base, float wet, float depth)
{
    float footprint = 2*TanHalf*depth/max(1, Resolution.y);
    float fine = 1-smoothstep(.006, .026, footprint);
    float detail = 1-smoothstep(.023, .079, footprint);
    float4 joint = StoneRelief(p*float3(2.7, 1.6, 2.3)+13.7);
    float4 crust = StoneRelief(p*9.4+joint.w*.61);
    float4 grit = float4(0, 0, 0, .5);
    if (fine > 0)
        grit = StoneRelief(p*39+crust.w*.46);
    float grain = (grit.w-.5)*fine;
    float patch = Noise(p*3.6+crust.w*.45+19);
    float exposed = saturate(n.y);

    // Interrupted quartz seams follow the bedding. Darker mica inclusions
    // and a broken transverse joint carry across the top and sides.
    float layer = dot(p, float3(.48, 2.8, -.69)) + .47*joint.w + .19*crust.w + .09*grain;
    float band = abs(frac(layer)-.5);
    float vein = (1-smoothstep(.012, .053+footprint, band))*smoothstep(.27, .61, patch)*detail;
    float fissure = joint.w-.53+.094*(crust.w-.5)+.043*grain;
    float crack = (1-smoothstep(.003, .027+footprint, abs(fissure)))*smoothstep(.27, .56, crust.w)*detail;
    float mica = smoothstep(.14, .32, -grain);
    float quartz = smoothstep(.16, .36, grain);
    float3 stone = base*(.64+.64*patch+.37*(crust.w-.5)*detail+.39*grain);
    stone *= lerp(float3(.85,.92,1.05), float3(1.17,1.03,.86), smoothstep(.05,.41,band));
    stone = lerp(stone, float3(.58,.53,.43), .63*vein+.29*quartz);
    stone *= (1-.61*mica)*(1-.71*crack);

    // Lichen colonizes the faces, moss collects on damp upward ledges.
    // Both use the same burned fraction as the surrounding forest floor.
    float burn = saturate(Fetch(p.xz).y);
    float growth = .54*patch+.46*crust.w+.28*grain;
    float moss = smoothstep(.57,.76,growth+.36*(exposed-.58))*(1-.68*crack);
    float colony = crust.w+.14*(joint.w-.5)+.31*grain;
    float lichen = smoothstep(.66,.75,colony)*smoothstep(.22,.48,patch)*detail;
    float3 pale = lerp(float3(.26,.29,.164),float3(.52,.47,.27),patch);
    stone = lerp(stone, pale, .79*lichen*(1-.87*burn));
    float3 cushion = lerp(float3(.045,.086,.019),float3(.21,.29,.056),saturate(patch+1.6*grain));
    stone = lerp(stone, lerp(cushion,float3(.054,.041,.032),burn), moss);

    // The water coat softens grain relief but leaves the deeper breaks.
    // The common lighting pass applies the wet Fresnel and sky response.
    float3 relief = joint.xyz*(.065+.24*crack*sign(fissure));
    relief += crust.xyz*(.15*detail)+grit.xyz*(.17*fine*(1-.51*wet));
    n = normalize(n-(relief-n*dot(n,relief)));
    return stone*(.71+.29*smoothstep(-.38,.29,n.y))*(1-wet*(.08+.16*crack));
}
