#pragma once
#include "Alpine.h"
#include <array>
#include <format>
#include <stdexcept>

namespace Avalanche
{
    // Each upload slot also contains a 2 m grid for the volumetric compute pass.
    constexpr size_t MaxVertices = 1600000;
    using V3 = DirectX::XMFLOAT3;
    using SnowField = std::array<DirectX::XMFLOAT4, 101 * 181>;

    inline float Ramp(float a, float b, float v)
    {
        float u = std::clamp((v - a) / (b - a), 0.f, 1.f);
        return u * u * (3 - 2 * u);
    }
    // A rock escarpment falls away beyond the material-point domain.
    inline float Bedrock(float x, float z)
    {
        const float g = Ground(x, z);
        const float edge = Ramp(94, 138, std::abs(x));
        const float drop = Ramp(149, 186, -z);
        if (edge + drop == 0)
            return g;
        float ridge = std::abs(std::sin(.083f * x + .13f * z + std::sin(.34f * z)));
        float rough = 8 * ridge + 2.4f * std::sin(.71f * z + .3f * x);
        return std::lerp(g, 20 + rough, edge) - drop * 46;
    }
    inline float Track(float x, float z, float t)
    {
        const float offset = std::abs(std::abs(z - 105) - 1.25f);
        const float imprint = 1 - Ramp(.34f, .52f, offset);
        const float shoulder = 1 - Ramp(.02f, .21f, std::abs(offset - .54f));
        const float tread = .5f + .5f * std::cos(18.48f * x + 5 * offset);
        return (1 - Ramp(-2.f, .9f, x - CatX(t))) * (-imprint * (.147f + .052f * tread) + shoulder * .082f);
    }
    inline void CheckTracks()
    {
        for (int i = 0; i <= 480; ++i)
        {
            const float x = CatX(.1f * i);
            if (x < -31 || x > 44 || (i >= 140 && x != 44) || Ground(x, 105) != Bedrock(x, 105))
                throw std::runtime_error("Snowcat route left the valley floor");
        }
        for (float z : {103.75f, 106.25f})
        {
            if (Track(0, z, 2) != 0 || Track(0, z, 7) > -.14f || Track(0, z, 7) != Track(0, z, 47) ||
                Track(0, z + .54f, 8) < .07f || Track(0, 105, 7) != 0)
                throw std::runtime_error("Snowcat track depth or persistence");
        }
        std::cout << "Twin tracks verified before, after and at rest\n";
    }

    namespace Range
    {
        inline float Rand(unsigned x)
        {
            x ^= x >> 16;
            x *= 0x7feb352d;
            x ^= x >> 15;
            x *= 0x846ca68b;
            x ^= x >> 16;
            return float(x >> 8) / 16777216.f;
        }
        inline V3 Normal(V3 a, V3 b, V3 c)
        {
            using namespace DirectX;
            V3 n;
            XMStoreFloat3(&n, XMVector3Normalize(XMVector3Cross(XMVectorSubtract(XMLoadFloat3(&b), XMLoadFloat3(&a)),
                                                                XMVectorSubtract(XMLoadFloat3(&c), XMLoadFloat3(&a)))));
            return n;
        }
        inline void Facet(Mesh& m, V3 a, V3 b, V3 c, uint32_t mat)
        {
            auto n = Normal(a, b, c);
            for (auto p : {a, b, c})
                m.push_back({p, mat, n, 0xffffff});
        }
        // Concentric irregular mountain chains, each ridge displaced at several angular frequencies.
        inline Mesh Mountains()
        {
            Mesh m;
            constexpr int N = 336;
            std::array<V3, N> prev{}, row{};
            for (int j = 0; j <= 50; ++j)
            {
                for (int i = 0; i < N; i++)
                {
                    float a = 6.2831853f * i / N;
                    float u = j / 50.f;
                    float r = 92 + u * 940;
                    float az = a + .044f * std::sin(7 * u + 5 * a);
                    auto ridge = [&](float f)
                    { return 1 - std::abs(std::sin(a * f + u * 11 + .65f * std::sin(3 * a + u * 13))); };
                    float strata = .5f + .5f * std::sin(u * 25 - 1.7f + .9f * std::sin(a * 8 + u * 7));
                    float bulk = .021f + .136f * ridge(6) + .125f * ridge(15) + .062f * ridge(38) + .15f * strata;
                    float y = r * (bulk + .06f * Rand(j * 368 + i)) + 37 * std::max(0.f, -std::cos(a));
                    y = std::lerp(-60.f, y, Ramp(167, 312, r)) - (1 - strata) * r * .075f;
                    row[i] = {r * std::sin(az), y, r * std::cos(az)};
                }
                if (j)
                    for (int i = 0; i < N; i++)
                    {
                        int k = (i + 1) % N;
                        Facet(m, prev[i], row[i], row[k], 2);
                        Facet(m, prev[i], row[k], prev[k], 2);
                    }
                prev = row;
            }
            return m;
        }
        inline void Grid(Mesh& out, const std::vector<float>& xs, const std::vector<float>& zs, float t, UINT flags)
        {
            size_t nx = xs.size(), nz = zs.size();
            static thread_local std::vector<Vertex> points;
            points.resize(nx * nz);
            for (size_t j = 0; j < nz; j++)
                for (size_t i = 0; i < nx; i++)
                {
                    float x = xs[i], z = zs[j], snow = Depth(x, z, (flags & 1) ? 0 : t);
                    float rut = (flags & 4) ? 0 : Track(x, z, t);
                    float y = Bedrock(x, z) + snow + rut;
                    // Collapse fine edge heights onto the coarser strip to avoid T-junction cracks.
                    if ((z == 102 || z == 108) && x >= -40 && x < 30)
                    {
                        float left = 2 * std::floor(x * .5f);
                        float now = (flags & 1) ? 0 : t;
                        y = std::lerp(Bedrock(left, z) + Depth(left, z, now),
                                      Bedrock(left + 2, z) + Depth(left + 2, z, now), (x - left) * .5f);
                    }
                    points[j * nx + i] = {{x, y, z}, 0, {}, 0xffffff};
                }
            for (size_t j = 0; j < nz; j++)
                for (size_t i = 0; i < nx; i++)
                {
                    size_t k = j * nx + i;
                    auto dx = points[i + 1 < nx ? k + 1 : k].p, ax = points[i ? k - 1 : k].p;
                    auto dz = points[j + 1 < nz ? k + nx : k].p, az = points[j ? k - nx : k].p;
                    float sx = (dx.y - ax.y) / (dx.x - ax.x), sz = (dz.y - az.y) / (dz.z - az.z);
                    float inv = 1 / std::sqrt(1 + sx * sx + sz * sz);
                    points[k].n = {-sx * inv, inv, -sz * inv};
                }
            for (size_t j = 1; j < nz; j++)
                for (size_t i = 1; i < nx; i++)
                {
                    size_t k = j * nx + i;
                    for (size_t index : {k - nx - 1, k - 1, k, k - nx - 1, k, k - nx})
                        out.push_back(points[index]);
                }
        }
        inline void Landscape(Mesh& out, float t, UINT flags)
        {
            static const Mesh distant = Mountains();
            out.insert(out.end(), distant.begin(), distant.end());
            static const auto xs = []
            {
                std::vector<float> x;
                for (int i = -70; i <= 70; i++)
                    x.push_back(i * 2.f);
                return x;
            }();
            static const auto zs = []
            {
                std::vector<float> z;
                for (int i = -224; i < 102; i += 2)
                    z.push_back(float(i));
                for (int j = 0; j < 48; j++)
                    z.push_back(102 + j * .125f);
                for (int i = 108; i <= 220; i += 2)
                    z.push_back(float(i));
                return z;
            }();
            // Insert short grouser intervals only in the transit corridor.
            static const auto fine = []
            {
                std::vector<float> x;
                for (int i = -140; i < -40; i += 2)
                    x.push_back(float(i));
                for (int i = -320; i < 240; i++)
                    x.push_back(i * .125f);
                for (int i = 30; i <= 140; i += 2)
                    x.push_back(float(i));
                return x;
            }();
            static const std::vector<float> nearZ(zs.begin(), zs.begin() + 164);
            static const std::vector<float> laneZ(zs.begin() + 163, zs.begin() + 212);
            static const std::vector<float> farZ(zs.begin() + 211, zs.end());
            Grid(out, xs, nearZ, t, flags);
            Grid(out, fine, laneZ, t, flags);
            Grid(out, xs, farZ, t, flags);
        }
        inline void Debris(Mesh& m, float t, UINT flags)
        {
            for (unsigned i = 1; i <= 1400; i++)
            {
                float x = (Rand(i * 10) - .5f) * 73;
                float z = -129 + 206 * Rand(i * 10 + 1);
                float time = Impact(x, z);
                if (z < -92)
                    time = 11 + Rand(i * 10 + 3) * 2;
                float age = t - time - Rand(i * 10 + 4) * 2.f;
                float life = 2.1f + Rand(i * 10 + 5) * 3.6f;
                bool active = !(flags & 33) && age >= 0 && age < life;
                float q = active ? age : 0;
                float phase = i * 2.17f + q * (.7f + 2 * Rand(i * 10 + 7));
                float r = .22f + Rand(i * 10 + 8) * (z < -90 ? 1.6f : .75f);
                float f = q / life;
                float scale = active ? Ramp(0, .08f, f) * (1 - Ramp(.78f, 1, f)) : 1;
                r *= std::max(.02f, scale);
                x += std::sin(float(i)) * q;
                z += q * (5 + 5 * Rand(i * 10 + 9));
                float y = active ? Ground(x, z) + Depth(x, z, t) + r * (.45f + 1.1f * std::abs(std::sin(q * 3))) : -160;
                // Broken plates with offset caps, chipped edges and an independent tumble axis.
                float roll = phase * 1.31f;
                float c = std::cos(phase), d = std::sin(phase), u = std::cos(roll), v = std::sin(roll);
                auto point = [&](float l, float h, float w)
                {
                    float z1 = w * u + h * v;
                    return V3{x + r * (l * c - z1 * d), y + r * (h * u - w * v), z + r * (l * d + z1 * c)};
                };
                V3 upper[5], lower[5];
                for (int k = 0; k < 5; ++k)
                {
                    unsigned seed = 21000 + 30 * i + k * 6;
                    float angle = k * 1.256637f + .48f * Rand(seed);
                    float l = std::cos(angle) * (.8f + .52f * Rand(seed + 1));
                    float w = std::sin(angle) * (.42f + .43f * Rand(seed + 2));
                    upper[k] = point(.91f * l, .18f + .19f * Rand(seed + 3), w);
                    lower[k] = point(l + .13f, -.15f - .14f * Rand(seed + 4), w * .93f);
                }
                for (int k = 0; k < 5; ++k)
                {
                    int n = (k + 1) % 5;
                    Facet(m, upper[k], lower[k], upper[n], 3);
                    Facet(m, lower[k], lower[n], upper[n], 3);
                    if (k > 0 && k < 4)
                    {
                        Facet(m, upper[0], upper[k], upper[n], 3);
                        Facet(m, lower[0], lower[n], lower[k], 3);
                    }
                }
            }
        }
    } // namespace Range
    inline void BuildMoving(Mesh& m, SnowField& field, float t, UINT flags)
    {
        m.reserve(MaxVertices);
        BuildAlpine(m, t, flags);
        Range::Landscape(m, t, flags);
        Range::Debris(m, t, flags);
        const float clock = (flags & 1) ? 0 : t;
        for (int j = 0; j <= 180; j++)
            for (int i = 0; i <= 100; i++)
            {
                float x = i * 2.f - 100, z = j * 2.f - 180;
                float h = Depth(x, z, clock);
                field[j * 101 + i] = {Ground(x, z) + h, Powder(x, z, clock), h, Ground(x, z)};
            }
    }
} // namespace Avalanche
