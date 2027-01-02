#pragma once

namespace Inferno
{
    // A second field records heat release in four vertical bands of the
    // actual foliage. Keep all deposits deterministic for timeline seeking.
    inline void CrownSources(Mesh& out, size_t first, FireField& field, float t, unsigned flags)
    {
        using namespace Alpine;
        constexpr size_t cells=96*96;
        std::fill(field.begin()+cells,field.end(),DirectX::XMFLOAT4{});
        const size_t last=out.size();
        const auto fuelVisible=[flags](unsigned material) {
            return material==11 || (material==20 && !(flags&16));
        };
        if(t>5 && t<41)
        {
            for(size_t i=first;i<last;i+=3)
            {
                const auto& v=out[i];
                if(!fuelVisible(v.material))continue;
                auto glow=[](const Vertex& a) {
                    return a.material==20?float((a.tint>>28)&7)/7.f:float(a.tint>>24)/255.f;
                };
                const float hot=(glow(v)+glow(out[i+1])+glow(out[i+2]))/3.f;
                if(hot<=0)continue;
                const V pos=(v.p+out[i+1].p+out[i+2].p)*(1.f/3.f);
                const float fx=pos.x+47.5f,fz=pos.z+47.5f;
                const int x=int(std::floor(fx)), z=int(std::floor(fz));
                if(unsigned(x)>=95 || unsigned(z)>=95)continue;
                // Bilinear deposits avoid smoke popping as a limb sways
                // across cells. Interpolate vertically across the band centres.
                const float h=std::clamp((pos.y-.3f)*.25f,0.f,3.f);
                const float source=hot*(v.material==11?.034f:.057f);
                for(int row=0; row<2; ++row)
                    for(int col=0; col<2; ++col)
                    {
                        auto& band=field[cells+96*(z+row)+x+col];
                        const float w=source*(row?fz-z:1-(fz-z))*(col?fx-x:1-(fx-x));
                        band.x+=w*std::max(0.f,1-h);
                        band.y+=w*std::max(0.f,1-std::abs(h-1));
                        band.z+=w*std::max(0.f,1-std::abs(h-2));
                        band.w+=w*std::max(0.f,h-2);
                    }
            }
            for(size_t j=cells;j<2*cells;++j)
            {
                auto& v=field[j];
                auto compress=[](float x){return x/(1+x);};
                v={compress(v.x),compress(v.y),compress(v.z),compress(v.w)};
            }
        }

        // Sample stable triangle IDs. Consumption advances the flight clock
        // so a fragment cannot spawn again on a later turn of the camera.
        Model m{out, {}};
        for(unsigned i=0;i<5600;++i)
        {
            unsigned key=61357*i+193;
            size_t j=first+3*size_t(Sample(key)*float((last-first)/3));
            const Vertex v=out[std::min(j+2,last-1)];
            float stage=Grove::FuelStage(v.tint);
            float u=(stage-.68f-.10f*Sample(key+1))/.21f;
            V center{0,-65,0};
            float r=.01f;
            float phase=0;
            if(!(flags&(1|512)) && fuelVisible(v.material) && u>0 && u<1 && t<40)
            {
                phase=Sample(key+2)*Tau+u*4+t*5.6f;
                float wind=1.7f+3*Sample(key+3);
                float lift=2.4f+Sample(key+4)*4.1f;
                center=v.p+V{wind*u+.36f*u*std::cos(phase),u*(lift-u*3.1f),.81f*u*std::sin(phase*.73f)};
                r=(.019f+.056f*Sample(key+5))*Ease(u*9)*Ease((1-u)*6)*Ease((40-t)*.4f);
            }
            r=std::max(.001f,r);
            auto side=Radial(phase)*r;
            auto axis=(Y*std::cos(phase*.77f)+Radial(phase+1.57f)*std::sin(phase*.77f))*r;
            m.Tri(center-side,center+side,center+axis*1.7f,{Finish(21),Sample(key+6)<.45f?0x211d1aU:0xbab4abU});
        }
    }

    inline void BuildMoving(Mesh& out, FireField& field, float t, unsigned flags)
    {
        using namespace Alpine;
        out.clear();
        static const Mesh valley = []
        {
            Mesh land;
            Model m{land, {}};
            auto point = [](float x, float z) { return V{x, Ground(x,z), z}; };
            for (int z=-100; z<100; ++z)
                for (int x=-100; x<100; ++x)
                    m.Quad(point(x,z), point(x,z+1), point(x+1,z+1), point(x+1,z), {Finish(0),0x786643});
            return land;
        }();
        out.insert(out.end(), valley.begin(), valley.end());
        const float clock = (flags&1) ? 0.f : t;
        for(int i=0;i<96*96;++i)
            field[i]=Fire(i%96-47.5f,i/96-47.5f,clock);
        BuildForest(out, t, flags);
        CrownSources(out, valley.size(), field, clock, flags);
        Model m{out, {}};
        // Lift incandescent fragments from hot cells. Each cohort samples its
        // launch second, so a moving fire line never drags airborne embers.
        for (unsigned i=1;i<=4600;++i)
        {
            const float life=1.5f+Sample(i)*3.3f;
            const float phase=clock/life+Sample(i+9200);
            const float u=phase-std::floor(phase), age=u*life;
            unsigned seed=i+5000u*unsigned(phase);
            const float x=-19+61*Sample(3*seed), z=-12+28*Sample(3*seed+1);
            const float heat=Fire(x,z,std::max(0.f,clock-age)).x;
            const float twist=age*4+seed%77;
            V p{x+age*(1.8f+Sample(i+7000))+.42f*std::sin(twist),
                Ground(x,z)+.35f+age*(5.2f+Sample(i+19000)*3-1.09f*age),
                z+.69f*std::cos(twist)};
            if ((flags&32) || heat<.14f || clock<age)
                p.y=-60;
            const float r=.004f+.033f*Sample(i+37000)*heat*(1-u);
            m.Tri(p-X*r,p+X*r,p+V{r*2,r*4,0},{Lamp,0xff9c20});
        }
    }
}
