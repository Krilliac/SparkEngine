#pragma once
#include <map>
#include <vector>
#include <array>
#include <cmath>

namespace NeonDivide
{
    using namespace DirectX;
    struct Tower
    {
        XMFLOAT4 rect;
        float height, seed, roof, unused;
    };
    struct District
    {
        static constexpr int Across = 12, Rows = 33, Count = Across * Rows;
        using Row = std::array<Tower, Across>;
        std::map<int, Row> cache;
        int center = INT_MAX, generated = 0, evicted = 0;
        std::array<Tower, Count> lots{};
        static Row Create(int z)
        {
            Row out{};
            for (int k = 0; k < Across; k++)
            {
                UINT h = UINT(z) * 0x9e3779b9u + UINT(k) * 0x7f4a7c15u + 37;
                auto random = [&]()
                {
                    h ^= h >> 16;
                    h *= 0x7feb352d;
                    h ^= h >> 15;
                    h *= 0x846ca68b;
                    h ^= h >> 16;
                    return (h & 65535) / 65536.f;
                };
                float x = 12.5f + 24 * (k / 2), end = x + 16 + 6 * random();
                float nearZ = 24.f * z + (z % 3 == 0 ? 6.f : 1.5f),
                      farZ = 24.f * z + (z % 3 == 2 || z % 3 == -1 ? 18.f : 22.5f);
                float high = 25 + random() * (k < 2 ? 95 : 165);
                out[k] = {{k % 2 ? x : -end, nearZ, k % 2 ? end : -x, farZ}, high, random() * 999, 0, 0};
            }
            return out;
        }
        void Update(float z)
        {
            int row = int(std::floor(z / 24.f));
            if (row == center)
                return;
            center = row;
            for (auto it = cache.begin(); it != cache.end();)
                if (std::abs(it->first - row) > Rows / 2)
                {
                    it = cache.erase(it);
                    ++evicted;
                }
                else
                    ++it;
            auto dst = lots.begin();
            for (int i = row - Rows / 2; i <= row + Rows / 2; i++)
            {
                auto it = cache.find(i);
                if (it == cache.end())
                {
                    it = cache.emplace(i, Create(i)).first;
                    ++generated;
                }
                dst = std::copy(it->second.begin(), it->second.end(), dst);
            }
        }
        void Report()
        {
            std::cout << std::format("District generated={} evicted={} resident={} towers={}\n", generated, evicted,
                                     cache.size(), Count);
        }
    };
    inline void CheckStream()
    {
        std::cout << "CPU-only district test\n";
        District d;
        for (int k = -150; k <= 150; k++)
        {
            d.Update(24.f * k - .01f);
            if (d.center != k - 1 || d.cache.size() != District::Rows || d.generated - d.evicted != District::Rows)
                throw std::runtime_error("Tile boundary or budget");
            auto snap = d.lots;
            d.Update(-24000);
            d.Update(24.f * (k - 1));
            if (memcmp(snap.data(), d.lots.data(), sizeof(snap)))
                throw std::runtime_error("Tile instability");
        }
        d.Report();
        std::cout << "District check passed 301 round trips\n";
    }
} // namespace NeonDivide
