#pragma once
#include "Dynamics.h"
#include "CameraPath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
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
            for (std::size_t i=0; i<g.size(); ++i)
            {
                require(std::isfinite(g[i]) && std::abs(g[i])<=3.001f,"invalid height field");
                if (i<80 || i>=80*127 || i%80==0 || i%80==79)
                    require(std::abs(g[i])<1e-5f,"nonzero outer seam");
            }
        };
        Grid a{},b{},c{};
        const Grid zero{};
        constexpr int stations = 41, current = stations * 3, rails = stations * 2;
        constexpr int lags = 51;
        static_assert(Dynamics::DeckCount == current + lags * rails);
        using DeckFrame = std::array<float, Dynamics::DeckCount>;
        const auto deck = [&](const Dynamics& d, float t)
        {
            DeckFrame result;
            result.fill(std::numeric_limits<float>::quiet_NaN());
            d.Deck(t, result.data());
            for (float depth : result)
                require(depth >= 0 && depth <= 1.0001f, "missing or invalid deck depth");
            return result;
        };
        {
            Dynamics calm(0,0,1);
            surface(calm,40,a);
            require(a==zero,"calm equilibrium emitted waves");
            require(deck(calm, 42) == DeckFrame{}, "calm deck is wet");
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
        {
            // The breaker travels towards -Z at 40 m/s. Check each rail and
            // the centre separately so a global sheet cannot hide in the mean.
            constexpr std::array<int, 3> probes{36, 20, 4}; // z = +64, 0, -64 m
            constexpr std::array<float, 3> threshold{.2f, .1f, .2f};
            const auto crest = [&](int p) { return 41.f - (4 * probes[p] - 80) / 40.f; };
            std::array<std::array<float, 3>, 3> arrival{}, onset{};
            // Retain independent 60 Hz observations for the 30 Hz rail history.
            std::array<std::array<float, rails>, 2 * lags + 1> history{};
            for (int frame = 0; frame <= 3000; ++frame)
            {
                const float t = frame / 60.f;
                const auto now = deck(coupled, t);
                auto& present = history[frame % history.size()];
                for (int i = 0; i < stations; ++i)
                    for (int side = 0; side < 2; ++side)
                        present[2 * i + side] = now[3 * i + 2 * side];
                for (int lag = 1; lag <= lags; ++lag)
                {
                    const auto& past = history[std::max(0, frame - 2 * lag) % history.size()];
                    for (int i = 0; i < rails; ++i)
                        require(std::abs(now[current + (lag - 1) * rails + i] - past[i]) < .0002f,
                                "wrong rail runoff history");
                }
                if (t < 37 || t > 46)
                    continue;
                for (int p = 0; p < 3; ++p)
                    for (int lane = 0; lane < 3; ++lane)
                    {
                        const float depth = now[3 * probes[p] + lane];
                        if (onset[lane][p] == 0 && depth > .002f)
                            onset[lane][p] = t;
                        if (arrival[lane][p] == 0 && depth >= threshold[lane])
                            arrival[lane][p] = t;
                    }
            }
            constexpr const char* names[] = {"Port", "Center", "Starboard"};
            for (int lane = 0; lane < 3; ++lane)
            {
                const auto& times = arrival[lane];
                const auto& first = onset[lane];
                std::cout << names[lane] << " visible > 0.002 m at z=+64/0/-64 m (s): "
                          << first[0] << ' ' << first[1] << ' ' << first[2] << '\n';
                std::cout << names[lane] << " wash >= " << threshold[lane] << " m at z=+64/0/-64 m (s): "
                          << times[0] << ' ' << times[1] << ' ' << times[2] << '\n';
                for (int p = 0; p < 3; ++p)
                {
                    require(first[p] >= crest(p) - 1.1f && first[p] <= times[p], "premature or missing visible wash");
                    require(times[p] > 0 && times[p] < crest(p) + 1.5f, "missing or late local deck wash");
                    if (p > 0)
                        require(times[p] - times[p - 1] > .7f, "deck flooded simultaneously");
                }
            }
        }
        Dynamics passive(1,1,1,false);
        Dynamics hullOnly(1,1,1,true,false);
        const float entry=coupled.Sample(49)[8];
        require(entry>26 && entry<34,"missing entry");
        float hullWave=0, hullResponse=0, cargoWave=0, cargoResponse=0, spread=0;
        const auto hit=coupled.Sample(49);
        const auto perturbation = [&](const Grid& grid, float x, float z)
        {
            const float u=x*.5f+39.5f, v=z*.5f+63.5f;
            require(u>=0 && u<79 && v>=0 && v<127,"probe outside grid");
            const int i=int(v)*80+int(u);
            return std::lerp(std::lerp(grid[i],grid[i+1],u-int(u)),
                             std::lerp(grid[i+80],grid[i+81],u-int(u)),v-int(v));
        };
        const float previous=float((int(std::round(entry*120))-1)/4)/30;
        surface(hullOnly,previous,a);
        surface(coupled,entry,b);
        const float x=hit[9],z=hit[10];
        // The remote breaker is negligible at cargo entry and during the last second.
        const auto carrier = [](float x, float z, float t)
        {
            const auto wave=[](float p){ float s=std::sin(p); return s+.22f*(s*s-.5f); };
            return 2.45f*wave(.009f*x+.049f*z+.993f*t+2.1f)
                +1.75f*wave(-.043f*x+.072f*z+1.339f*t+4.7f)
                +1.10f*wave(.109f*x+.095f*z+1.761f*t+.5f)
                +.60f*wave(-.089f*x+.260f*z+3.202f*t+2.8f);
        };
        require(std::abs(carrier(x,z,entry)+perturbation(a,x,z)-coupled.ImpactSurface())<.002f,"contact probe disagrees with fluid");
        require(std::abs(perturbation(a,x,z)-perturbation(b,x,z))<.35f,"rendered water detached from cargo");
        {
            // The breaker drains before a different crest crosses the starboard rail.
            const auto dry = deck(coupled, 49), end = deck(coupled, 50);
            const float maximum = *std::max_element(dry.begin(), dry.begin() + current);
            require(maximum < .05f, "breaker wash did not drain by 49 s");
            std::array<float, current> inlet{};
            for (int step = 1; step <= 30; ++step)
            {
                const float t = 49 + step / 30.f;
                const auto pose = coupled.Sample(t);
                surface(coupled, t, a);
                for (int i = 0; i < current; ++i)
                {
                    if (end[i] < .05f)
                        continue;
                    const float along = float(4 * (i / 3) - 80);
                    const float bow = std::max(0.f, (along - 44) / 36), aft = std::max(0.f, (-along - 59) / 21);
                    const float side = (i % 3 - 1) * (14 - 13.65f * bow * bow - 4.25f * aft * aft);
                    const float up = 7 * std::cos(pose[2]) - side * std::sin(pose[2]);
                    const float px = side * std::cos(pose[2]) + 7 * std::sin(pose[2]);
                    const float py = pose[0] + up * std::cos(pose[1]) + along * std::sin(pose[1]);
                    const float pz = along * std::cos(pose[1]) - up * std::sin(pose[1]);
                    inlet[i] = std::max(inlet[i], carrier(px,pz,t) + perturbation(a,px,pz) - py);
                }
            }
            for (int i = 0; i < current; ++i)
                require(end[i] < .05f || inlet[i] > 0, "wet deck without fresh local overtopping");
            constexpr int starboard = 18 * 3 + 2; // z = -8 m
            std::cout << "Deck max at 49 s (m): " << maximum << ", starboard z=-8 m peak overtopping/end depth (m): "
                      << inlet[starboard] << ' ' << end[starboard] << '\n';
            require(end[starboard] >= .05f, "missing late starboard refill");
        }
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
            for (std::size_t i=0;i<a.size();++i)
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
