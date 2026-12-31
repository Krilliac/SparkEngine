#pragma once
#include "Dynamics.h"
#include <array>
#include <cmath>
#include <algorithm>

namespace Tempest
{
    struct Listener
    {
        std::array<float, 3> position, right, forward;
        bool bridge;
    };

    inline Listener FreeListener(float x, float y, float z, float yaw, float pitch)
    {
        const float c = std::cos(yaw), s = std::sin(yaw), cp = std::cos(pitch);
        return {{x, y, z}, {c, 0, -s}, {s * cp, std::sin(pitch), c * cp}, false};
    }

    // Rendering and stereo share screen right even as the vessel rolls.
    inline Listener FilmListener(float t, const Dynamics& dynamics)
    {
        using V = std::array<float, 3>;
        const auto frame = dynamics.Sample(t);
        const auto rotate = [](float& x, float& y, float angle)
        {
            const float c = std::cos(angle), s = std::sin(angle), old = x;
            x = c * x - s * y;
            y = s * old + c * y;
        };
        const auto ship = [&](V v)
        {
            rotate(v[0], v[1], -frame[2]);
            rotate(v[1], v[2], -frame[1]);
            v[1] += frame[0];
            return v;
        };
        const auto unit = [](V v)
        {
            const float length = std::hypot(v[0], v[1], v[2]);
            for (auto& x : v)
                x /= std::max(length, 1e-6f);
            return v;
        };
        const auto cross = [](V a, V b) -> V
        {
            return {a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]};
        };
        const bool bridge = t >= 18 && t < 26;
        const bool rail = t >= 43.45f && t < 47;
        V eye, aim;
        if (t < 12)
        {
            eye = {48+5*t, 9+.65f*t, 206-9*t};
            aim = {0, 8, 31-2*t};
        }
        else if (t < 18)
        {
            eye = {53, 20+5*std::sin(t*.4f), 90-(t-12)*10};
            aim = {0, 12, eye[2]-26};
        }
        else if (bridge)
        {
            eye = ship({4+.7f*std::sin(t*.6f), 21.45f, -47.8f});
            aim = ship({12-2*(t-18), 14, 35});
        }
        else if (t < 31)
        {
            eye = {43+1.2f*(t-26), 28, 32-(t-26)*3.7f};
            aim = {std::lerp(14.f,std::clamp(frame[4],14.f,27.f),.65f),
                   std::lerp(13.f,std::max(2.f,frame[5]),.65f), 10};
        }
        else if (t < 34.5f)
        {
            // Track spray and the floating box from the lee side.
            eye = {48-(t-31)*2, 11+.52f*(t-31), -14+(t-31)*1.8f};
            aim = {frame[4], frame[5]*.6f, frame[6]};
        }
        else if (rail)
        {
            eye = ship({14.85f,12.85f,-49+4.8f*(t-43.45f)});
            aim = ship({13,7.4f,-32+5*(t-43.45f)});
        }
        else
        {
            const float u=t-34.5f;
            eye = {125+3*u,42+1.8f*u,-158+11*u};
            aim = {0,11,30-3*u};
        }
        V up{0,1,0};
        if (bridge || rail)
        {
            up = ship(up);
            up[1] -= frame[0];
        }
        else
            eye[1] += .45f * std::sin(1.8f*t);
        V forward = unit({aim[0]-eye[0],aim[1]-eye[1],aim[2]-eye[2]});
        V right = unit(cross(up,forward));
        if (!bridge && !rail)
        {
            const V vertical = cross(forward,right);
            const float angle = .024f*std::sin(.93f*t);
            for (int i=0;i<3;i++)
                right[i]=right[i]*std::cos(angle)+vertical[i]*std::sin(angle);
        }
        return {eye,right,forward,bridge};
    }
}
