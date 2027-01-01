#pragma once

namespace Inferno
{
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
