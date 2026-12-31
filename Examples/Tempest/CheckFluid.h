#pragma once
#include "Dynamics.h"
#include "CameraPath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace Tempest
{
    inline void CheckFluid()
    {
        using Grid = std::array<float, 80 * 128>;
        const auto require = [](bool condition, const char* what)
        {
            if (!condition)
                throw std::runtime_error(what);
        };
        const auto surface = [&](const Dynamics& d, float t, Grid& g)
        {
            g.fill(std::numeric_limits<float>::quiet_NaN());
            d.Surface(t,g.data());
            for (size_t i=0; i<g.size(); ++i)
            {
                require(std::isfinite(g[i]) && std::abs(g[i])<=3.001f,"invalid height field");
                if (i<80 || i>=80*127 || i%80==0 || i%80==79)
                    require(std::abs(g[i])<1e-5f,"nonzero outer seam");
            }
        };
        Grid a{},b{},c{};
        const Grid zero{};
        {
            Dynamics calm(0,0,1);
            surface(calm,40,a);
            require(a==zero,"calm equilibrium emitted waves");
        }
        {
            Fluid pulse(0);
            pulse.Exchange(1,1,2,0,0,1,1);
            pulse.Advance();
            require(pulse.Sample(21,1).h==0,"initial pulse deposited remotely");
            float remote=0;
            for(int step=0;step<90;++step)
            {
                pulse.Advance();
                remote=std::max(remote,std::abs(pulse.Sample(21,1).h));
            }
            require(remote>1e-5f,"isolated pulse did not propagate");
            std::cout<<"Isolated pulse at 20 m: "<<remote<<'\n';
        }
        Dynamics coupled;
        Dynamics passive(1,1,1,false);
        Dynamics hullOnly(1,1,1,true,false);
        const float entry=coupled.Sample(49)[8];
        require(entry>26 && entry<34,"missing entry");
        float hullWave=0, hullResponse=0, cargoWave=0, cargoResponse=0, spread=0;
        const auto hit=coupled.Sample(49);
        const auto nearHit = [&](const Grid& grid)
        {
            const float u=hit[9]*.5f+39.5f, v=hit[10]*.5f+63.5f;
            require(u>=0 && u<79 && v>=0 && v<127,"impact outside grid");
            const int i=int(v)*80+int(u);
            return std::lerp(std::lerp(grid[i],grid[i+1],u-int(u)),
                             std::lerp(grid[i+80],grid[i+81],u-int(u)),v-int(v));
        };
        const float previous=float((int(std::round(entry*120))-1)/4)/30;
        surface(hullOnly,previous,a);
        surface(coupled,entry,b);
        const float x=hit[9],z=hit[10];
        const auto wave=[](float p){ float s=std::sin(p); return s+.22f*(s*s-.5f); };
        const float carrier=2.45f*wave(.009f*x+.049f*z+.993f*entry+2.1f)
            +1.75f*wave(-.043f*x+.072f*z+1.339f*entry+4.7f)
            +1.10f*wave(.109f*x+.095f*z+1.761f*entry+.5f)
            +.60f*wave(-.089f*x+.260f*z+3.202f*entry+2.8f);
        require(std::abs(carrier+nearHit(a)-coupled.ImpactSurface())<.002f,"contact probe disagrees with fluid");
        require(std::abs(nearHit(a)-nearHit(b))<.35f,"rendered water detached from cargo");
        for (int k=0; k<500; ++k)
        {
            const float t=k*.1f;
            surface(coupled,t,a);
            surface(passive,t,b);
            surface(hullOnly,t,c);
            require(b==zero,"one-way path still displaces water");
            const auto f=coupled.Sample(t), p=passive.Sample(t), h=hullOnly.Sample(t);
            if (t<entry)
            {
                require(a==c,"cargo emitted before contact");
                hullResponse=std::max(hullResponse,std::abs(f[0]-p[0]));
            }
            if (t>entry && t<entry+4)
                cargoResponse=std::max(cargoResponse,std::abs(f[5]-h[5]));
            for (size_t i=0;i<a.size();++i)
            {
                if (t<entry-.1f)
                    hullWave=std::max(hullWave,std::abs(a[i]));
                if (t>entry && t<entry+4)
                {
                    const float signal=std::abs(a[i]-c[i]);
                    cargoWave=std::max(cargoWave,signal);
                    const float dx=2.f*float(i%80)-79-hit[9];
                    const float dz=2.f*float(i/80)-127-hit[10];
                    if (dx*dx+dz*dz>18*18)
                        spread=std::max(spread,signal);
                }
            }
        }
        std::cout<<"Hull surface/pose, cargo surface/pose, remote wave (m): "
                 <<hullWave<<' '<<hullResponse<<' '<<cargoWave<<' '<<cargoResponse<<' '<<spread<<'\n';
        require(hullWave>.001f && hullResponse>.0001f,"hull feedback missing");
        require(cargoWave>.001f && cargoResponse>.0001f,"cargo feedback missing");
        require(spread>1e-5f,"no propagating response");
        surface(coupled,entry-.001f,a);
        surface(hullOnly,entry-.001f,c);
        require(a==c,"cargo feedback appeared before first wet tick");
        surface(coupled,entry+.33f,a);
        surface(coupled,44.f,b);
        surface(coupled,entry+.33f,c);
        require(a==c && a!=b,"seek changed simulation");
        const auto l=FilmListener(21,coupled);
        require(l.bridge && !FilmListener(31,coupled).bridge,"wrong listener");
    }
}
