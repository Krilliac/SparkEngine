#pragma once

#include <array>
#include <format>
#include <stdexcept>
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace Genesis
{
    // Unindexed world-space triangles, in metres. Tint is sRGB packed as 0xRRGGBB.
    struct Vertex
    {
        DirectX::XMFLOAT3 p;
        uint32_t material;
        DirectX::XMFLOAT3 n;
        uint32_t tint;
    };
    static_assert(sizeof(Vertex) == 32);
    using Mesh = std::vector<Vertex>;

    namespace Alpine
    {
        using V = DirectX::XMFLOAT3;
        constexpr V X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
        constexpr float Tau = 6.283185307f;

        // Material numbers are shared by the terrain, fauna and DXR hit shader.
        enum Finish : uint32_t
        {
        };
        struct Surface
        {
            Finish material;
            uint32_t tint;
        };

        inline V operator+(V a, V b)
        {
            return {a.x + b.x, a.y + b.y, a.z + b.z};
        }
        inline V operator-(V a, V b)
        {
            return {a.x - b.x, a.y - b.y, a.z - b.z};
        }
        inline V operator*(V a, float s)
        {
            return {a.x * s, a.y * s, a.z * s};
        }
        inline V Cross(V a, V b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }
        inline V Unit(V v)
        {
            return v * (1.f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        }
        inline V Radial(float a)
        {
            return {std::cos(a), 0, std::sin(a)};
        }
        inline float Ease(float t)
        {
            const float f = std::clamp(t, 0.f, 1.f);
            return f * f * (3 - 2 * f);
        }
        // Keep surface detail stable when seeking the timeline.
        inline float Sample(uint32_t n)
        {
            n ^= n >> 16;
            n *= 0x7feb352du;
            n ^= n >> 15;
            n *= 0x846ca68bu;
            return static_cast<float>((n ^ (n >> 16)) >> 8) / 16777216.f;
        }

        struct Frame
        {
            V origin, x = X, y = Y, z = Z;
            V Map(V p) const { return origin + x * p.x + y * p.y + z * p.z; }
        };

        struct Model
        {
            Mesh& out;
            Frame frame;

            void Tri(V a, V b, V c, Surface s) const
            {
                a = frame.Map(a);
                b = frame.Map(b);
                c = frame.Map(c);
                const V n = Unit(Cross(b - a, c - a));
                // Freeze the spray axis and microstructure before wind deforms the canopy.
                if (s.material == 3)
                {
                    auto length = [](V v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
                    float ab = length(b - a), ac = length(c - a);
                    uint32_t seed = (uint32_t(ab * 20) * 31u + uint32_t(ac * 20) * 97u) & 127u;
                    s.tint |= (seed << 24) | (ab > ac ? 0x80000000u : 0u);
                }
                out.push_back({a, s.material, n, s.tint});
                out.push_back({b, s.material, n, s.tint});
                out.push_back({c, s.material, n, s.tint});
            }
            void Quad(V a, V b, V c, V d, Surface s) const
            {
                Tri(a, b, c, s);
                Tri(c, d, a, s);
            }
            // Extrude a counter-clockwise profile along its normal.
            void Prism(V a, V b, V c, V d, V span, Surface s) const
            {
                Quad(d, c, b, a, s);
                Quad(a + span, b + span, c + span, d + span, s);
                Quad(a, b, b + span, a + span, s);
                Quad(b, c, c + span, b + span, s);
                Quad(c, d, d + span, c + span, s);
                Quad(d, a, a + span, d + span, s);
            }
            void Box(V center, V size, Surface s) const
            {
                const V a = center - size * .5f, b = a + X * size.x;
                Prism(a, b, b + Y * size.y, a + Y * size.y, Z * size.z, s);
            }
            void Beam(V a, V b, float width, float height, Surface s) const
            {
                const V axis = Unit(b - a);
                const V side = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis));
                const V u = side * (.5f * width), v = Cross(axis, side) * (.5f * height);
                Prism(a - u - v, a + u - v, a + u + v, a - u + v, b - a, s);
            }
            void Tube(V a, V b, float r, float end, Surface s, int sides = 8, bool closed = true) const
            {
                const V axis = Unit(b - a);
                const V u = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis)), v = Cross(axis, u);
                V p = u;
                for (int i = 1; i <= sides; ++i)
                {
                    const float angle = Tau * float(i) / float(sides);
                    const V q = i == sides ? u : u * std::cos(angle) + v * std::sin(angle);
                    Quad(a + p * r, a + q * r, b + q * end, b + p * end, s);
                    if (closed)
                    {
                        Tri(a, a + q * r, a + p * r, s);
                        Tri(b, b + p * end, b + q * end, s);
                    }
                    p = q;
                }
            }
        };
    } // namespace Alpine
} // namespace Genesis
